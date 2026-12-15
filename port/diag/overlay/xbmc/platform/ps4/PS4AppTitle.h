// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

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
  for (size_t i = 0; i < count; ++i)
  {
    const auto* entry = data + 20 + i * 16;
    const size_t key = LE(entry, 2), length = LE(entry + 4), offset = LE(entry + 12);
    if (key >= values - keys || LE(entry + 2, 2) != 0x0204 ||
        offset >= size - values || length > size - values - offset)
      continue;
    const auto* field = data + keys + key;
    if (values - keys - key < 6 || std::memcmp(field, "TITLE", 6)) continue;
    const auto* text = data + values + offset;
    size_t n = 0;
    while (n < length && text[n]) ++n;
    while (n && text[n-1] <= 32) --n;
    if (!n || n >= capacity || !ValidUtf8(text, n)) return false;
    for (size_t j = 0; j < n; ++j)
      out[j] = text[j] < 32 ? ' ' : static_cast<char>(text[j]);
    out[n] = 0;
    return true;
  }
  return false;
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
