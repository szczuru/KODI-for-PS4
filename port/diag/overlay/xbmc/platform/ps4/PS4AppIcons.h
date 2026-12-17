// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "PS4AppTitle.h"

#include <string_view>

namespace PS4AppIcons
{
constexpr size_t MAX_BYTES = 1024 * 1024;
constexpr size_t BUDGET = 32 * MAX_BYTES;

struct Icon
{
  char path[64]{};
  unsigned char* data{};
  size_t size{};
};

inline bool Valid(const unsigned char* png, size_t size)
{
  static constexpr unsigned char header[]{137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82};
  static constexpr unsigned char end[]{0,0,0,0,73,69,78,68,174,66,96,130};
  if (size < 57 || size > MAX_BYTES || std::memcmp(png, header, sizeof(header)) ||
      std::memcmp(png + size - sizeof(end), end, sizeof(end)))
    return false;
  const auto w = PS4AppTitle::BE(png + 16);
  const auto h = PS4AppTitle::BE(png + 20);
  return w && h && w <= 1024 && h <= 1024;
}

// Populated once, before GUI workers start. Only paths for installed IDs
// are keys. A texture request can never trigger a filesystem scan.
struct Snapshot
{
  Icon icons[512]{};
  size_t count{};
  size_t used{};

  const Icon* Find(std::string_view path) const
  {
    if (path.size() != sizeof("/user/appmeta/AAAA00000/icon0.png") - 1 ||
        path.substr(0, 14) != "/user/appmeta/")
      return nullptr;
    for (size_t i = 0; i < count; ++i)
      if (path == icons[i].path)
        return &icons[i];
    return nullptr;
  }

  template<typename Allocate>
  bool Add(const char* path, const unsigned char* png, size_t size, Allocate allocate)
  {
    if (count >= 512 || size > BUDGET - used || !Valid(png, size) ||
        std::strlen(path) >= sizeof(icons[0].path))
      return false;
    auto* data = static_cast<unsigned char*>(allocate(size));
    if (!data)
      return false;
    std::memcpy(data, png, size);
    auto& icon = icons[count++];
    std::memcpy(icon.path, path, std::strlen(path) + 1);
    icon.data = data;
    icon.size = size;
    used += size;
    return true;
  }
};

const Icon* Find(std::string_view path);
} // namespace PS4AppIcons
