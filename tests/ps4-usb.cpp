// SPDX-License-Identifier: GPL-2.0-or-later
#include "PS4USBCheck.h"
#include <cassert>
using namespace KODI::PLATFORM::PS4::USB;
int main()
{
  assert(PartitionName("da0s1"));
  assert(PartitionName("da10p12"));
  assert(!PartitionName("da0"));
  assert(!PartitionName("da0s0"));
  assert(!PartitionName("da0p1/../other"));
  assert(!PartitionName("da0p123"));
  assert(!PartitionName("ada0s1"));
  assert(!PartitionName("da"));
  assert(!PartitionName(nullptr));
  uint8_t b[512]{};
  assert(!std::strcmp(Signature(b, 511), "short"));
  assert(!std::strcmp(Signature(b, 512), "unknown"));
  b[510] = 0x55;
  b[511] = 0xaa;
  std::memcpy(b + 3, "NTFS    ", 8);
  assert(!std::strcmp(Signature(b, 512), "NTFS-uncertain"));
  b[12] = 2;
  b[13] = 8;
  b[43] = 1;
  assert(!std::strcmp(Signature(b, 512), "NTFS"));
  b[12] = 16;
  assert(!std::strcmp(Signature(b, 512), "NTFS"));
  std::memcpy(b + 3, "EXFAT   ", 8);
  assert(!std::strcmp(Signature(b, 512), "exFAT"));
  std::memcpy(b + 3, "MSDOS5.0", 8);
  std::memcpy(b + 82, "FAT32   ", 8);
  assert(!std::strcmp(Signature(b, 512), "FAT32"));
}
