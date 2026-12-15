// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

namespace PS4AppTitle
{
// Read only the UTF-8 TITLE field. Never trust offsets, alignment or NUL
// termination from installed packages. Keep startup independent of Kodi/GUI.
inline uint32_t LE(const unsigned char* p, unsigned width = 4)
{
  uint32_t value = 0;
  for (unsigned i = 0; i < width; ++i)
    value |= static_cast<uint32_t>(p[i]) << (8 * i);
  return value;
}

inline bool ValidUtf8(const unsigned char* s, size_t n)
{
  for (size_t i = 0; i < n;)
  {
    unsigned c = s[i++];
    if (c < 128) continue;
    if (c < 0xc2 || c > 0xf4) return false;
    unsigned extra = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
    if (extra > n - i || (c == 0xe0 && s[i] < 0xa0) || (c == 0xed && s[i] >= 0xa0) ||
        (c == 0xf0 && s[i] < 0x90) || (c == 0xf4 && s[i] >= 0x90)) return false;
    while (extra--)
      if ((s[i++] & 0xc0) != 0x80) return false;
  }
  return true;
}

inline bool Parse(const unsigned char* data, size_t size, char* out, size_t capacity)
{
  if (size < 20 || std::memcmp(data, "\0PSF", 4)) return false;
  const size_t keys = LE(data + 8), values = LE(data + 12), count = LE(data + 16);
  if (keys < 20 || keys > values || values > size || count > (keys - 20) / 16)
    return false;
  bool fallback = false;
  for (size_t i = 0; i < count; ++i)
  {
    const auto* entry = data + 20 + i * 16;
    const size_t key = LE(entry, 2), length = LE(entry + 4), offset = LE(entry + 12);
    if (key >= values - keys || LE(entry + 2, 2) != 0x0204 ||
        offset >= size - values || length > size - values - offset)
      continue;
    const auto* field = data + keys + key;
    const size_t remaining = values - keys - key;
    if (remaining < 6 || std::memcmp(field, "TITLE", 5)) continue;
    const bool mainTitle = field[5] == 0;
    if (!mainTitle && (fallback || remaining < 9 || field[5] != '_' || field[8] != 0 ||
                       field[6] < '0' || field[6] > '9' || field[7] < '0' || field[7] > '9'))
      continue;
    const auto* text = data + values + offset;
    size_t n = 0;
    while (n < length && text[n]) ++n;
    while (n && text[n-1] <= 32) --n;
    if (!n || n >= capacity || !ValidUtf8(text, n)) continue;
    for (size_t j = 0; j < n; ++j)
      out[j] = text[j] < 32 ? ' ' : static_cast<char>(text[j]);
    out[n] = 0;
    if (mainTitle) return true;
    fallback = true;
  }
  return fallback;
}

inline uint32_t BE(const unsigned char* p)
{
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

inline size_t Read(int fd, unsigned char* out, size_t count)
{
  size_t used = 0;
  while (used < count)
  {
    const ssize_t n = read(fd, out + used, count - used);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    used += static_cast<size_t>(n);
  }
  return used;
}

// Only the plain PARAM.SFO metadata entry. Bound reads even on damaged
// packages, never scan the game's payload or rely on stat on Orbis.
inline size_t PackageSfo(int fd, unsigned char* buf, size_t capacity)
{
  unsigned char header[32];
  if (Read(fd, header, sizeof(header)) != sizeof(header) || BE(header) != 0x7f434e54)
    return 0;
  const uint32_t count = BE(header + 16), table = BE(header + 24);
  if (!count || count > 4096 || table > 16 * 1024 * 1024 ||
      lseek(fd, table, SEEK_SET) != static_cast<off_t>(table))
    return 0;
  unsigned char entries[32 * 16];
  for (uint32_t first = 0; first < count; first += 16)
  {
    const size_t bytes = (count - first < 16 ? count - first : 16) * 32;
    if (Read(fd, entries, bytes) != bytes) return 0;
    for (size_t i = 0; i < bytes; i += 32)
    {
      const auto* entry = entries + i;
      if (BE(entry) != 0x1000) continue;
      const uint32_t offset = BE(entry + 16), size = BE(entry + 20);
      if (size < 20 || size > capacity || offset > 64 * 1024 * 1024 ||
          lseek(fd, offset, SEEK_SET) != static_cast<off_t>(offset))
        return 0;
      return Read(fd, buf, size) == size ? size : 0;
    }
  }
  return 0;
}

struct Source
{
  const char* path;
  bool package;
};
inline constexpr Source sources[] = {
    {"/system_data/priv/appmeta/%s/param.sfo", false},
    {"/system_data/priv/appmeta/external/%s/param.sfo", false},
    {"/user/appmeta/%s/param.sfo", false},
    {"/user/app/%s/sce_sys/param.sfo", false},
    {"/user/app/%s/app.pkg", true},
};
inline constexpr size_t sourceCount = sizeof(sources) / sizeof(sources[0]);

struct Stats
{
  unsigned opened{}, parsed{};
  int lastError{};
};

inline bool Load(const char* path, bool package, unsigned char* buffer, size_t capacity,
                 char* out, size_t outSize, Stats& stats)
{
  const int fd = open(path, O_RDONLY);
  if (fd < 0)
  {
    stats.lastError = errno;
    return false;
  }
  ++stats.opened;
  const size_t size = package ? PackageSfo(fd, buffer, capacity) : Read(fd, buffer, capacity);
  close(fd);
  if (!Parse(buffer, size, out, outSize)) return false;
  ++stats.parsed;
  return true;
}

inline void WriteName(FILE* file, const char* text)
{
  if (!*text) return;
  std::fputs(",\"name\":\"", file);
  for (; *text; ++text)
  {
    if (*text == '"' || *text == '\\') std::fputc('\\', file);
    std::fputc(static_cast<unsigned char>(*text), file);
  }
  std::fputc('"', file);
}
} // namespace PS4AppTitle
