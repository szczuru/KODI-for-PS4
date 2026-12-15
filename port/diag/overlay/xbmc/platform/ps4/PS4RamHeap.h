/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include <cstddef>
#include <cstdint>

/* Segmented heap on PS4 direct memory.
 *
 * The flexible pool (512 MB) backs libc malloc and is the real ceiling of
 * Kodi's C++ heap.  Direct memory (about 4.5 GB) is CPU-visible when mapped
 * WB_ONION, so this heap carves it into 64 MB segments and suballocates
 * them.  Small, hot objects stay in libc; large and long-lived buffers use
 * this heap through ps4_heap_* or ps4_bulk_*.
 *
 * The arena never migrates live pointers: realloc allocates in the other
 * pool, copies and frees.  free() classifies a pointer with a range
 * registry, so a libc pointer is never dereferenced as an arena block.
 */

#ifdef __cplusplus
extern "C"
{
#endif

  enum Ps4RamDomain
  {
    PS4_RAM_DOMAIN_P0 = 0, /* Kodi core/UI */
    PS4_RAM_DOMAIN_P1, /* PVR/EPG */
    PS4_RAM_DOMAIN_P2, /* Python/add-ons */
    PS4_RAM_DOMAIN_P3, /* video */
    PS4_RAM_DOMAIN_P4, /* textures */
    PS4_RAM_DOMAIN_P5, /* add-on install */
    PS4_RAM_DOMAIN_COUNT
  };

  enum Ps4RamFlags
  {
    PS4_RAM_DEFAULT = 0,
    PS4_RAM_GPU_READ = 1u << 0 /* dedicated WC_GARLIC mapping, not the arena */
  };

  /* Arena */
  void PS4RamHeapInit();
  void PS4RamHeapShutdown();

  /* Data is 64-byte aligned unless a larger alignment is requested.  The
   * allocation is always backed by direct memory; routing decisions belong
   * to ps4_heap_* and PS4BulkAlloc. */
  void* ps4_ram_alloc(size_t bytes, const char* tag);
  void* ps4_ram_alloc_ex(size_t bytes, const char* tag, unsigned flags, int domain);

  /* Diagnostic routing hint: while set, every allocation on this thread goes
   * to the direct arena with that domain, regardless of size.  -1 restores
   * the size-based flex/direct decision.  Implemented with a thread-pointer
   * key, not thread_local (the PS4 TLS block is not reserved). */
  void ps4_ram_set_thread_domain(int domain);
  int ps4_ram_get_thread_domain();

  /* Domain to use for this allocation, or -1.  Applies the hint only to
   * bulk buffers (>=16 KB) so small library allocations stay in flex. */
  int ps4_ram_alloc_domain(size_t bytes);

  /* Domain chosen by the flex-floor policy, or -1 to stay in flex. */
  int ps4_ram_choose_domain(size_t bytes, int hint);

  /* Recent availability samples for allocation routing.  The kernel queries
   * are cached for a short interval so operator new does not pay a kernel
   * call per allocation; use the raw KODI::MEMORY helpers when an exact
   * reading is required (GUI memory display, logs). */
  uint64_t ps4_ram_available_flexible();
  uint64_t ps4_ram_available_direct();
  void* ps4_ram_alloc_aligned(
      size_t bytes, size_t alignment, const char* tag, unsigned flags, int domain);
  void* ps4_ram_realloc(void* ptr, size_t bytes, const char* tag);
  void ps4_ram_free(void* ptr);

  size_t ps4_ram_usable_size(const void* ptr);
  bool ps4_ram_owns(const void* ptr);
  void ps4_ram_trim();
  size_t ps4_ram_used(int domain);
  size_t ps4_ram_mapped();
  size_t ps4_ram_arena_cap();
  int ps4_ram_segment_count();
  void ps4_ram_log_stats(const char* reason);

  /* Heap facade used by operator new/delete and by CPython.  Allocations
   * below the threshold go to libc malloc; larger ones go to the arena.
   * The facade is opt-in until the console validates it. */
  bool ps4_heap_enabled();
  void* ps4_heap_alloc(size_t bytes, const char* tag);
  void* ps4_heap_alloc_aligned(size_t bytes, size_t alignment, const char* tag);
  void* ps4_heap_realloc(void* ptr, size_t bytes, const char* tag);
  void ps4_heap_free(void* ptr);
  size_t ps4_heap_usable_size(const void* ptr);

#ifdef __cplusplus
}
#endif
