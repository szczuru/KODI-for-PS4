// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "PS4RamHeap.h"

namespace PS4VideoMemory
{
// The packaged libavutil calls posix_memalign(..., 64, size) for both
// av_malloc and av_mallocz. Avoid moving the SDK's small allocations,
// page-aligned mappings or unreasonably large requests into the arena.
inline bool TryAllocate(void** out, size_t alignment, size_t bytes)
{
  if (!out || alignment != 64 || !bytes || bytes > INT32_MAX || !ps4_heap_enabled())
    return false;
  // swscale also needs small aligned coefficient arrays. Under pressure
  // keep those with the image planes, away from libc and worker stacks.
  if (bytes < 16384 && ps4_ram_choose_domain(bytes, -1) < 0)
    return false;
  void* block = ps4_ram_alloc_aligned(bytes, alignment, "av-aligned", PS4_RAM_DEFAULT,
                                      PS4_RAM_DOMAIN_P3);
  if (!block)
    return false;
  *out = block;
  return true;
}
} // namespace PS4VideoMemory
