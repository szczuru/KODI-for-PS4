// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace KODI::PLATFORM::PS4::USB
{
// Only inspect USB partition nodes, never whole disks or user-supplied paths.
inline bool PartitionName(const char* name)
{
  if (!name || name[0] != 'd' || name[1] != 'a')
    return false;
  const char* p = name + 2;
  for (; *p >= '0' && *p <= '9'; ++p)
    if (p - name >= 4)
      return false;
  if (p == name + 2 || (*p != 's' && *p != 'p'))
    return false;
  ++p;
  if (*p < '1' || *p > '9')
    return false;
  if (p[1] == '\0')
    return true;
  return p[1] >= '0' && p[1] <= '9' && p[2] == '\0';
}

inline const char* Signature(const uint8_t* data, size_t count)
{
  if (!data || count < 512)
    return "short";
  if (data[510] != 0x55 || data[511] != 0xaa)
    return "unknown";
  if (std::memcmp(data + 3, "NTFS    ", 8) == 0)
  {
    unsigned sector = data[11] | (data[12] << 8);
    unsigned cluster = data[13];
    uint64_t length = 0;
    std::memcpy(&length, data + 40, sizeof(length));
    if (sector >= 512 && sector <= 4096 && !(sector & (sector - 1)) &&
        cluster && cluster <= 128 && !(cluster & (cluster - 1)) &&
        !data[14] && !data[15] && !data[16] && length)
      return "NTFS";
    return "NTFS-uncertain";
  }
  if (std::memcmp(data + 3, "EXFAT   ", 8) == 0)
    return "exFAT";
  if (std::memcmp(data + 82, "FAT32   ", 8) == 0)
    return "FAT32";
  return "unknown";
}
} // namespace KODI::PLATFORM::PS4::USB

#if defined(__ORBIS__)
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <dirent.h>
#include <fcntl.h>
#include <orbis/libkernel.h>
#include <set>
#include <string>
#include <sys/stat.h>

namespace KODI::PLATFORM::PS4::USB
{
inline void CheckPartition(FILE* log, const std::string& name, bool listed)
{
  if (!PartitionName(name.c_str()))
    return;
  const auto path = "/dev/" + name;
  struct stat st{};
  const int status = lstat(path.c_str(), &st);
  const int error = status < 0 ? errno : 0;
  if (status == 0 && !S_ISCHR(st.st_mode) && !S_ISBLK(st.st_mode))
  {
    std::fprintf(log, "%s not a block/character device\n", name.c_str());
    return;
  }
  const int fd = sceKernelOpen(path.c_str(), O_RDONLY, 0);
  if (fd < 0)
  {
    std::fprintf(log, "%s listed=%d stat_errno=%d open=0x%08x\n", name.c_str(), listed,
                 error, static_cast<unsigned>(fd));
    return;
  }
  alignas(4096) uint8_t sector[4096]{};
  const auto size = sceKernelRead(fd, sector, sizeof(sector));
  sceKernelClose(fd);
  if (size > sizeof(sector))
    std::fprintf(log, "%s read=0x%08x\n", name.c_str(), static_cast<unsigned>(size));
  else
    std::fprintf(log, "%s bytes=%zu type=%s\n", name.c_str(), size, Signature(sector, size));
}

inline void Inspect(const std::string& request)
{
  static std::atomic_flag active = ATOMIC_FLAG_INIT;
  if (active.test_and_set())
    return;
  struct Release
  {
    ~Release() { active.clear(); }
  } release;
  FILE* log = std::fopen("/data/kodi/ntfs-native.log", "w");
  if (!log)
    return;
  std::fprintf(log, "PS4 USB native 1.1 read only request=%s\n", request.c_str());
  std::set<std::string> names;
  unsigned disks = 0;
  if (DIR* dir = opendir("/dev"))
  {
    errno = 0;
    while (const auto* ent = readdir(dir))
    {
      const auto* name = ent->d_name;
      if (PartitionName(name) && names.size() < 64)
        names.insert(name);
      else if (name[0] == 'd' && name[1] == 'a' && std::strlen(name) <= 4 && name[2] &&
               std::strspn(name + 2, "0123456789") == std::strlen(name + 2))
        ++disks;
    }
    const int error = errno;
    closedir(dir);
    std::fprintf(log, "/dev disks=%u partitions=%zu readdir_errno=%d\n", disks, names.size(), error);
  }
  else
    std::fprintf(log, "/dev opendir_errno=%d\n", errno);
  std::fflush(log);
  for (const auto& name : names)
    CheckPartition(log, name, true);
  // Some devices allow opening a partition but don't expose a directory entry.
  for (int bus = 0; bus < 4; ++bus)
    for (char scheme : {'s', 'p'})
      for (int part = 1; part <= 4; ++part)
      {
        const auto name = "da" + std::to_string(bus) + scheme + std::to_string(part);
        if (!names.count(name))
          CheckPartition(log, name, false);
      }
  std::fprintf(log, "DONE\n");
  std::fclose(log);
}
} // namespace KODI::PLATFORM::PS4::USB
#endif
