/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "PS4RamHeap.h"

#include <sys/stat.h>
#ifndef PS4_DIAG
#define PS4_DIAG 1
#endif
#include "PS4OwnerHooks.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <unistd.h>

#if defined(__ORBIS__)
#include "utils/MemUtils.h"

#include <orbis/libkernel.h>
#endif

namespace
{

constexpr uint64_t kSegmentMagic = 0x5053345345474D31ULL; /* PS4SEGM1 */
constexpr uint64_t kBlockMagic = 0x505334424C4B3031ULL; /* PS4BLK01 */
constexpr uint64_t kPrefixMagic = 0x5053345052465831ULL; /* PS4PRFX1 */
constexpr uint64_t kCanary = 0x5053345341464554ULL; /* PS4SAFET */
constexpr size_t kBlockHeader = 64;
constexpr size_t kPrefixBytes = 16;
constexpr size_t kMinBlock = 256;
constexpr size_t kSegmentAlign = 2 * 1024 * 1024;
constexpr int kBins = 24;
constexpr int kMaxRanges = 128;
constexpr int kMaxSegments = 128;
constexpr int kDefaultSegmentMb = 64;
constexpr int kDefaultCacheSegments = 2;
constexpr int kDefaultReserveMb = 256;
constexpr int kDefaultHeapThresholdKb = 64;
/* The direct pool is about 4.5 GiB.  The arena may use the whole pool minus
 * the reserve; the probe validated 4 GiB retained with ~510 MB free, and the
 * reserve check below still stops before VideoOut/GNM lose their headroom.
 * The fallback keeps the previous validated size when the kernel does not
 * report a total. */
constexpr uint64_t kFallbackArenaBytes = 4ULL * 1024ULL * 1024ULL * 1024ULL;
constexpr uint64_t kMinArenaBytes = 512ULL * 1024ULL * 1024ULL;
constexpr uint64_t kRequestedMask = 0x00FFFFFFFFFFFFFFULL;

/* Owner hooks: no-ops until PS4RuntimeStart() installs the real ledger. */
int NoOwnerIndex()
{
  return -1;
}

int AdmitAnyOwner(int /*owner*/, uint64_t /*bytes*/, int* softHit)
{
  if (softHit != nullptr)
    *softHit = 0;
  return 1;
}

void IgnoreOwnerAccount(int /*owner*/, int64_t /*bytes*/)
{
}

PS4OwnerIndexFn g_ownerIndex = NoOwnerIndex;
PS4OwnerAdmitFn g_ownerAdmit = AdmitAnyOwner;
PS4OwnerAccountFn g_ownerAccount = IgnoreOwnerAccount;

struct Segment;
struct Block;

/* 64-byte header.  sizeAndFlags packs the block size in bits 1..55, the
 * free flag in bit 0 and the P0-P5 domain in bits 56..63. */
struct Block
{
  uint64_t magic;
  uint64_t canary;
  uint64_t sizeAndFlags;
  uint64_t requested;
  Segment* segment;
  Block* prev;
  Block* next;
  Block* freeNext;
};
static_assert(sizeof(Block) == kBlockHeader, "block header must stay 64 bytes");

struct Segment
{
  uint64_t magic;
  uint64_t canary;
  size_t mapSize;
  void* base;
  off_t phys;
  uint32_t dedicated;
  uint32_t cached;
  Segment* next;
  Segment* prev;
  Segment* cacheNext;
  Block* bins[kBins];
  size_t usedBytes;
  size_t requestedBytes;
  size_t peakBytes;
  char tag[32];
};

constexpr size_t kSegmentHeader = (sizeof(Segment) + kBlockHeader - 1) & ~(kBlockHeader - 1);
static_assert(kSegmentHeader >= sizeof(Segment), "segment header does not fit");
static_assert(kSegmentHeader % kBlockHeader == 0, "segment header must preserve alignment");

struct AllocPrefix
{
  uint64_t magic;
  Block* block;
};
static_assert(sizeof(AllocPrefix) == kPrefixBytes, "prefix must stay 16 bytes");

struct Range
{
  std::atomic<uintptr_t> base;
  std::atomic<uintptr_t> end;
};

/* PTHREAD_MUTEX_INITIALIZER is constant-initialized, so operator new can
 * enter the arena from a static constructor before dynamic initialization. */
pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
std::atomic<bool> g_initialized{false};

class MutexGuard
{
public:
  explicit MutexGuard(pthread_mutex_t& mutex) : m_mutex(&mutex) { pthread_mutex_lock(m_mutex); }
  ~MutexGuard()
  {
    if (m_mutex)
      pthread_mutex_unlock(m_mutex);
  }
  MutexGuard(const MutexGuard&) = delete;
  MutexGuard& operator=(const MutexGuard&) = delete;
  void Unlock()
  {
    if (m_mutex)
    {
      pthread_mutex_unlock(m_mutex);
      m_mutex = nullptr;
    }
  }

private:
  pthread_mutex_t* m_mutex;
};

Segment* g_active = nullptr;
Segment* g_cache = nullptr;
std::atomic<int> g_cacheCount{0};

std::atomic<uint64_t> g_used[PS4_RAM_DOMAIN_COUNT]{};
std::atomic<uint64_t> g_peak[PS4_RAM_DOMAIN_COUNT]{};
std::atomic<uint64_t> g_allocations{0};
std::atomic<uint64_t> g_frees{0};
std::atomic<uint64_t> g_failures{0};
std::atomic<uint64_t> g_segments{0};
std::atomic<uint64_t> g_mapped{0};
std::atomic<uint64_t> g_trimmed{0};

/* A thread can pin its allocations to one direct-memory domain regardless of
 * size.  A PVR add-on sets PS4_RAM_DOMAIN_P1 while it loads its playlist/EPG
 * so those buffers never compete for the small flexible pool.
 *
 * Do NOT use thread_local here: the PS4 static binary lays the variable at a
 * negative %fs offset (movl -0xe0(%rax) after movq %fs:0x0) in a TLS block the
 * loader does not reserve, so the read returns garbage and every allocation
 * ends up in the arena (0.1.3q froze the main thread and aborted at startup).
 * Key a pair of atomics on the thread pointer instead; reading %fs:0 is safe
 * and never touches the TLS block. */
std::atomic<uintptr_t> g_hintThread{0};
std::atomic<int> g_hintDomain{-1};

/* Only bulk buffers move to the direct arena under the hint.  curl and the
 * other libraries the PVR calls allocate small handles on the same thread;
 * routing those to the arena turned a 65 KB playlist read into an
 * "Out of memory(27)" from libcurl and 55 rejected frees. */
constexpr size_t kHintMinBytes = 16 * 1024;

/* Per-tag accounting: "who allocated how much in the arena".  The window
 * counters are reset on every `tags` dump, so a burst (textures, PVR, a
 * download) is visible even when the cumulative totals are dominated by the
 * GUI.  Kept under g_mutex, updated from AllocFromSegmentLocked. */
struct TagStat
{
  const char* tag;
  uint64_t allocs;
  uint64_t bytes;
  uint64_t windowAllocs;
  uint64_t windowBytes;
};
constexpr int kMaxTagStats = 64;
TagStat g_tagStats[kMaxTagStats] = {};
int g_tagCount = 0;

void UpdateTagLocked(const char* tag, size_t bytes)
{
  if (!tag || tag[0] == '\0')
    tag = "?";
  for (int i = 0; i < g_tagCount; ++i)
  {
    if (g_tagStats[i].tag == tag || std::strcmp(g_tagStats[i].tag, tag) == 0)
    {
      g_tagStats[i].allocs++;
      g_tagStats[i].bytes += bytes;
      g_tagStats[i].windowAllocs++;
      g_tagStats[i].windowBytes += bytes;
      return;
    }
  }
  if (g_tagCount >= kMaxTagStats)
    return;
  TagStat& entry = g_tagStats[g_tagCount++];
  entry.tag = tag;
  entry.allocs = 1;
  entry.bytes = bytes;
  entry.windowAllocs = 1;
  entry.windowBytes = bytes;
}

inline uintptr_t CurrentThreadToken()
{
#if defined(__x86_64__) || defined(__i386__)
  return reinterpret_cast<uintptr_t>(__builtin_thread_pointer());
#else
  return reinterpret_cast<uintptr_t>(pthread_self());
#endif
}

Range g_ranges[kMaxRanges];
std::atomic<uint32_t> g_rangeCount{0};
std::atomic<uint32_t> g_rangeSeq{0};

std::atomic<int> g_heapEnabled{-1};
std::atomic<int> g_segmentMb{-1};
std::atomic<int> g_cacheLimit{-1};
std::atomic<int> g_reserveMb{-1};
std::atomic<int> g_heapThresholdKb{-1};

void RamLog(const char* format, ...)
{
#if !defined(__ORBIS__)
  if (std::getenv("PS4_RAM_QUIET") != nullptr)
    return;
#endif

  char message[288];
  va_list args;
  va_start(args, format);
  const int written = std::vsnprintf(message, sizeof(message), format, args);
  va_end(args);
  if (written <= 0)
    return;

  char line[384];
  const int length = std::snprintf(line, sizeof(line), "PS4RAM %s\n", message);
  if (length <= 0)
    return;
  const size_t total =
      static_cast<size_t>(length) < sizeof(line) ? static_cast<size_t>(length) : sizeof(line) - 1;

#if defined(__ORBIS__) && PS4_DIAG
  const int fd = open("/data/kodi/ram.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
  if (fd >= 0)
  {
    (void)write(fd, line, total);
    close(fd);
  }
#elif !defined(__ORBIS__)
  (void)fwrite(line, 1, total, stderr);
#else
  (void)line;
  (void)total;
#endif

}

size_t AlignUp(size_t value, size_t alignment)
{
  if (alignment == 0 || (alignment & (alignment - 1)) != 0)
    return 0;
  if (value > SIZE_MAX - (alignment - 1))
    return 0;
  return (value + alignment - 1) & ~(alignment - 1);
}

size_t NextPow2(size_t value)
{
  if (value <= 1)
    return 1;
  size_t result = 1;
  while (result < value)
  {
    if (result > SIZE_MAX / 2)
      return 0;
    result <<= 1;
  }
  return result;
}

int EnvInt(const char* name, int fallback, int minimum, int maximum)
{
  const char* env = std::getenv(name);
  if (!env || env[0] == '\0')
    return fallback;
  int value = std::atoi(env);
  if (value < minimum)
    value = minimum;
  if (value > maximum)
    value = maximum;
  return value;
}

int FileInt(const char* path, int fallback, int minimum, int maximum)
{
  FILE* file = std::fopen(path, "r");
  if (!file)
    return fallback;
  int value = 0;
  const int count = std::fscanf(file, "%d", &value);
  std::fclose(file);
  if (count != 1)
    return fallback;
  if (value < minimum)
    value = minimum;
  if (value > maximum)
    value = maximum;
  return value;
}

int SegmentMegabytes()
{
  int cached = g_segmentMb.load(std::memory_order_relaxed);
  if (cached >= 0)
    return cached;

  int megabytes = EnvInt("PS4_RAM_SEGMENT_MB", kDefaultSegmentMb, 4, 256);
  const size_t rounded = NextPow2(static_cast<size_t>(megabytes));
  megabytes = static_cast<int>(rounded > 256 ? 256 : rounded);
  g_segmentMb.store(megabytes, std::memory_order_relaxed);
  return megabytes;
}

size_t SegmentBytes()
{
  return static_cast<size_t>(SegmentMegabytes()) * 1024ULL * 1024ULL;
}

int CacheLimit()
{
  int cached = g_cacheLimit.load(std::memory_order_relaxed);
  if (cached >= 0)
    return cached;
  cached = EnvInt("PS4_RAM_CACHE_SEGMENTS", kDefaultCacheSegments, 0, 16);
  g_cacheLimit.store(cached, std::memory_order_relaxed);
  return cached;
}

size_t ReserveBytes()
{
  int cached = g_reserveMb.load(std::memory_order_relaxed);
  if (cached < 0)
  {
    cached = EnvInt("PS4_RAM_RESERVE_MB", kDefaultReserveMb, 128, 2048);
    g_reserveMb.store(cached, std::memory_order_relaxed);
  }
  return static_cast<size_t>(cached) * 1024ULL * 1024ULL;
}

/* Flexible-memory policy (docs/MEMORY-POLICY.md).  flex is a scarce,
 * GPU-visible pool: keep a floor free and divert to the arena when an
 * allocation would eat it.  Values are read once from the policy file. */
struct MemPolicy
{
  int floorMb;
  int criticalMb;
  int thresholdKb;
};

MemPolicy LoadMemPolicy()
{
  MemPolicy policy{144, 112, kDefaultHeapThresholdKb};
  FILE* file = std::fopen("/data/kodi/mem-policy.conf", "r");
  if (!file)
    return policy;
  char line[128];
  while (std::fgets(line, sizeof(line), file))
  {
    int value = 0;
    if (std::sscanf(line, "flex_floor_mb=%d", &value) == 1 && value >= 8 && value <= 256)
      policy.floorMb = value;
    else if (std::sscanf(line, "flex_critical_mb=%d", &value) == 1 && value >= 4 && value <= 128)
      policy.criticalMb = value;
    else if (std::sscanf(line, "direct_threshold_kb=%d", &value) == 1 && value >= 0 &&
             value <= 4096)
      policy.thresholdKb = value;
  }
  std::fclose(file);
  return policy;
}

const MemPolicy& Policy()
{
  static const MemPolicy policy = LoadMemPolicy();
  return policy;
}

/* Precedence: environment, per-run marker, policy file, code default.  Do
 * not cache the default before /data is mounted; otherwise the policy file
 * (and its direct_threshold_kb) would never be seen on a normal boot.  Once
 * /data exists the value is cached and this path disappears from operator
 * new. */
size_t HeapThresholdBytes()
{
  int cached = g_heapThresholdKb.load(std::memory_order_relaxed);
  if (cached < 0)
  {
    cached = EnvInt("PS4_RAM_HEAP_KB", -1, -1, 4096);
    if (cached < 0 && access("/data/kodi", F_OK) == 0)
    {
      cached = FileInt("/data/kodi/heap-threshold-kb", -1, -1, 4096);
      if (cached < 0)
        cached = Policy().thresholdKb;
    }
    if (cached < 0)
      return static_cast<size_t>(kDefaultHeapThresholdKb) * 1024ULL;
    g_heapThresholdKb.store(cached, std::memory_order_relaxed);
  }
  return static_cast<size_t>(cached) * 1024ULL;
}

uint64_t AvailableDirect()
{
#if defined(__ORBIS__)
  return KODI::MEMORY::GetAvailableDirectMemorySize();
#else
  return 8ULL * 1024ULL * 1024ULL * 1024ULL;
#endif
}

uint64_t AvailableFlexible()
{
#if defined(__ORBIS__)
  return KODI::MEMORY::GetAvailableFlexibleMemorySize();
#else
  return 0;
#endif
}

uint64_t DirectTotal()
{
#if defined(__ORBIS__)
  return static_cast<uint64_t>(sceKernelGetDirectMemorySize());
#else
  return 8ULL * 1024ULL * 1024ULL * 1024ULL;
#endif
}

/* Allocation routing asks for the flexible/direct availability on a very
 * hot path (operator new, Python, PVR).  sceKernelAvailable*MemorySize is a
 * kernel call, so keep a short-lived sample: 50 ms for flex (the floor
 * decision) and 100 ms for direct (the arena mapping guard).  A stale value
 * only changes which pool is tried first; the allocator still falls back on
 * failure, so this cannot turn a successful allocation into a failure. */
constexpr int64_t kFlexSampleTtlUs = 50000;
constexpr int64_t kDirectSampleTtlUs = 100000;

struct RouteSample
{
  std::atomic<int64_t> stampUs{-1};
  std::atomic<uint64_t> bytes{0};
};

RouteSample g_flexSample;
RouteSample g_directSample;

uint64_t SampleRoute(RouteSample& sample, uint64_t (*read)(), int64_t ttlUs)
{
#if defined(__ORBIS__)
  /* Kernel process clock (microseconds, wall time): Orbis CLOCK_MONOTONIC
   * advances 6-15x slower than wall time, which stretched these TTLs. */
  const int64_t now = static_cast<int64_t>(sceKernelGetProcessTime());
#else
  const int64_t now = std::chrono::duration_cast<std::chrono::microseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
#endif
  const int64_t stamp = sample.stampUs.load(std::memory_order_acquire);
  if (stamp >= 0 && now >= stamp && now - stamp < ttlUs)
    return sample.bytes.load(std::memory_order_relaxed);

  int64_t expected = stamp;
  if (sample.stampUs.compare_exchange_strong(expected, now, std::memory_order_acq_rel))
  {
    const uint64_t value = read();
    sample.bytes.store(value, std::memory_order_relaxed);
    return value;
  }
  /* Another thread is sampling.  Its previous value is a safe hint; if it
   * has not published one yet, read directly instead of treating the pool
   * as empty. */
  const uint64_t cached = sample.bytes.load(std::memory_order_relaxed);
  return cached != 0 ? cached : read();
}

/* Total direct memory minus the GPU/VideoOut reserve.  A marker or the
 * environment can lower it, never raise it above the real pool. */
uint64_t ArenaCapBytes()
{
  static std::atomic<uint64_t> cached{0};
  const uint64_t previous = cached.load(std::memory_order_relaxed);
  if (previous != 0)
    return previous;

  const uint64_t total = DirectTotal();
  const uint64_t reserve = ReserveBytes();
  uint64_t cap = total > reserve + kMinArenaBytes ? total - reserve : kFallbackArenaBytes;

  int configuredMb = EnvInt("PS4_RAM_ARENA_MAX_MB", -1, -1, 16384);
  if (configuredMb < 0)
    configuredMb = FileInt("/data/kodi/ram-arena-max-mb", -1, -1, 16384);
  if (configuredMb > 0)
  {
    const uint64_t requested = static_cast<uint64_t>(configuredMb) * 1024ULL * 1024ULL;
    if (requested < cap)
      cap = requested;
  }

  cached.store(cap, std::memory_order_relaxed);
  return cap;
}

size_t BlockSize(const Block* block)
{
  return static_cast<size_t>((block->sizeAndFlags >> 1) & 0x007FFFFFFFFFFFFFULL);
}

int BlockDomain(const Block* block)
{
  return static_cast<int>((block->sizeAndFlags >> 56) & 0xFF);
}

bool BlockIsFree(const Block* block)
{
  return (block->sizeAndFlags & 1) != 0;
}

void SetBlockState(Block* block, size_t size, bool free, int domain)
{
  block->sizeAndFlags =
      (size << 1) | (free ? 1ULL : 0ULL) | (static_cast<uint64_t>(domain & 0xFF) << 56);
}

/* `requested` carries the public byte count in bits 0..55 and owner index+1
 * in bits 56..63.  0 means "no owner", so a block freed from another thread
 * is still credited to the add-on that allocated it. */
size_t BlockRequested(const Block* block)
{
  return static_cast<size_t>(block->requested & kRequestedMask);
}

int BlockOwner(const Block* block)
{
  const unsigned encoded = static_cast<unsigned>((block->requested >> 56) & 0xFF);
  return encoded == 0 ? -1 : static_cast<int>(encoded - 1);
}

void SetBlockRequested(Block* block, size_t requested, int owner)
{
  const uint64_t ownerBits = owner >= 0 ? static_cast<uint64_t>(owner + 1) : 0;
  block->requested = (static_cast<uint64_t>(requested) & kRequestedMask) | (ownerBits << 56);
}

int BinFor(size_t size)
{
  size_t units = size >> 6;
  int bin = 0;
  while (units > 1)
  {
    units >>= 1;
    ++bin;
  }
  return bin < kBins ? bin : kBins - 1;
}

bool ValidSegment(const Segment* segment)
{
  return segment && segment->magic == kSegmentMagic && segment->canary == kCanary &&
         segment->base != nullptr && segment->mapSize >= kSegmentHeader + kMinBlock;
}

bool ValidBlock(const Block* block)
{
  if (!block || block->magic != kBlockMagic || block->canary != kCanary)
    return false;
  const size_t size = BlockSize(block);
  return size >= kMinBlock && size % kBlockHeader == 0;
}

void RangeAddLocked(uintptr_t base, size_t size)
{
  const uint32_t seq = g_rangeSeq.load(std::memory_order_relaxed);
  g_rangeSeq.store(seq + 1, std::memory_order_release);

  uint32_t count = g_rangeCount.load(std::memory_order_relaxed);
  if (count < kMaxRanges)
  {
    uint32_t index = 0;
    while (index < count && g_ranges[index].base.load(std::memory_order_relaxed) < base)
      ++index;
    for (uint32_t i = count; i > index; --i)
    {
      g_ranges[i].base.store(g_ranges[i - 1].base.load(std::memory_order_relaxed),
                             std::memory_order_relaxed);
      g_ranges[i].end.store(g_ranges[i - 1].end.load(std::memory_order_relaxed),
                            std::memory_order_relaxed);
    }
    g_ranges[index].base.store(base, std::memory_order_relaxed);
    g_ranges[index].end.store(base + size, std::memory_order_relaxed);
    g_rangeCount.store(count + 1, std::memory_order_relaxed);
  }
  else
  {
    RamLog("range table full; arena free classification degraded");
  }

  g_rangeSeq.store(seq + 2, std::memory_order_release);
}

void RangeRemoveLocked(uintptr_t base)
{
  const uint32_t seq = g_rangeSeq.load(std::memory_order_relaxed);
  g_rangeSeq.store(seq + 1, std::memory_order_release);

  const uint32_t count = g_rangeCount.load(std::memory_order_relaxed);
  for (uint32_t i = 0; i < count; ++i)
  {
    if (g_ranges[i].base.load(std::memory_order_relaxed) != base)
      continue;
    for (uint32_t j = i; j + 1 < count; ++j)
    {
      g_ranges[j].base.store(g_ranges[j + 1].base.load(std::memory_order_relaxed),
                             std::memory_order_relaxed);
      g_ranges[j].end.store(g_ranges[j + 1].end.load(std::memory_order_relaxed),
                            std::memory_order_relaxed);
    }
    g_rangeCount.store(count - 1, std::memory_order_relaxed);
    break;
  }

  g_rangeSeq.store(seq + 2, std::memory_order_release);
}

bool RangeContains(const void* pointer)
{
  const uintptr_t address = reinterpret_cast<uintptr_t>(pointer);
  for (;;)
  {
    const uint32_t first = g_rangeSeq.load(std::memory_order_acquire);
    if ((first & 1) != 0)
    {
      std::this_thread::yield();
      continue;
    }

    const uint32_t count = g_rangeCount.load(std::memory_order_relaxed);
    uint32_t low = 0;
    uint32_t high = count;
    bool found = false;
    while (low < high)
    {
      const uint32_t middle = (low + high) / 2;
      const uintptr_t base = g_ranges[middle].base.load(std::memory_order_relaxed);
      const uintptr_t end = g_ranges[middle].end.load(std::memory_order_relaxed);
      if (address < base)
        high = middle;
      else if (address >= end)
        low = middle + 1;
      else
      {
        found = true;
        break;
      }
    }

    const uint32_t second = g_rangeSeq.load(std::memory_order_acquire);
    if (first == second)
      return found;
  }
}

bool MapSegment(size_t mapSize, size_t alignment, void** base, off_t* phys)
{
#if defined(__ORBIS__)
  *base = nullptr;
  *phys = 0;
  int rc = sceKernelAllocateDirectMemory(0, static_cast<off_t>(sceKernelGetDirectMemorySize()),
                                         mapSize, alignment, ORBIS_KERNEL_WB_ONION, phys);
  if (rc != 0 && alignment > 64 * 1024)
  {
    /* A 2 MB-aligned physical block is a nice-to-have for mapping, not a
     * requirement: retry at the allocator's 64 KiB granularity before
     * giving up, so physical fragmentation cannot veto a segment. */
    rc = sceKernelAllocateDirectMemory(0, static_cast<off_t>(sceKernelGetDirectMemorySize()),
                                       mapSize, 64 * 1024, ORBIS_KERNEL_WB_ONION, phys);
  }
  if (rc != 0)
    return false;

  rc = sceKernelMapDirectMemory(base, mapSize, ORBIS_KERNEL_PROT_CPU_RW, 0, *phys, alignment);
  if (rc != 0 || !*base)
  {
    *base = nullptr;
    rc = sceKernelMapDirectMemory(base, mapSize, ORBIS_KERNEL_PROT_CPU_RW, 0, *phys, 64 * 1024);
  }
  if (rc != 0 || !*base)
  {
    (void)sceKernelReleaseDirectMemory(*phys, mapSize);
    *phys = 0;
    *base = nullptr;
    return false;
  }
  return true;
#else
  (void)alignment;
  void* mapping =
      mmap(nullptr, mapSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (mapping == MAP_FAILED)
    return false;
  *base = mapping;
  *phys = 0;
  return true;
#endif
}

void UnmapSegment(void* base, size_t mapSize, off_t phys)
{
#if defined(__ORBIS__)
  (void)sceKernelMunmap(base, mapSize);
  (void)sceKernelReleaseDirectMemory(phys, mapSize);
#else
  (void)phys;
  (void)munmap(base, mapSize);
#endif
}

Segment* SegmentInit(void* base, size_t mapSize, off_t phys, bool dedicated, const char* tag)
{
  auto* segment = static_cast<Segment*>(base);
  std::memset(segment, 0, sizeof(*segment));
  segment->magic = kSegmentMagic;
  segment->canary = kCanary;
  segment->mapSize = mapSize;
  segment->base = base;
  segment->phys = phys;
  segment->dedicated = dedicated ? 1 : 0;
  if (tag)
  {
    std::strncpy(segment->tag, tag, sizeof(segment->tag) - 1);
    segment->tag[sizeof(segment->tag) - 1] = '\0';
  }

  char* start = static_cast<char*>(base) + kSegmentHeader;
  size_t usable = mapSize - kSegmentHeader;
  const size_t misaligned = reinterpret_cast<uintptr_t>(start) & (kBlockHeader - 1);
  if (misaligned != 0)
  {
    start += kBlockHeader - misaligned;
    usable -= kBlockHeader - misaligned;
  }
  usable &= ~(kBlockHeader - 1);

  auto* block = reinterpret_cast<Block*>(start);
  block->magic = kBlockMagic;
  block->canary = kCanary;
  SetBlockState(block, usable, true, PS4_RAM_DOMAIN_P2);
  block->requested = 0;
  block->segment = segment;
  block->prev = nullptr;
  block->next = nullptr;
  block->freeNext = nullptr;
  segment->bins[BinFor(usable)] = block;
  return segment;
}

void InsertFreeLocked(Segment* segment, Block* block)
{
  const int bin = BinFor(BlockSize(block));
  block->freeNext = segment->bins[bin];
  segment->bins[bin] = block;
  block->sizeAndFlags |= 1ULL;
}

void RemoveFreeLocked(Segment* segment, Block* block)
{
  const int bin = BinFor(BlockSize(block));
  Block** link = &segment->bins[bin];
  while (*link)
  {
    if (*link == block)
    {
      *link = block->freeNext;
      block->freeNext = nullptr;
      return;
    }
    link = &(*link)->freeNext;
  }
}

Block* FindFreeLocked(Segment* segment, size_t needed)
{
  for (int bin = BinFor(needed); bin < kBins; ++bin)
  {
    for (Block* block = segment->bins[bin]; block; block = block->freeNext)
    {
      if (BlockSize(block) >= needed)
        return block;
    }
  }
  return nullptr;
}

void SplitLocked(Segment* segment, Block* block, size_t needed)
{
  const size_t size = BlockSize(block);
  if (size < needed + kMinBlock)
    return;

  auto* rest = reinterpret_cast<Block*>(reinterpret_cast<char*>(block) + needed);
  rest->magic = kBlockMagic;
  rest->canary = kCanary;
  SetBlockState(rest, size - needed, true, BlockDomain(block));
  rest->requested = 0;
  rest->segment = segment;
  rest->prev = block;
  rest->next = block->next;
  rest->freeNext = nullptr;
  if (rest->next)
    rest->next->prev = rest;
  block->next = rest;
  SetBlockState(block, needed, false, BlockDomain(block));
  InsertFreeLocked(segment, rest);
}

Block* CoalesceLocked(Segment* segment, Block* block)
{
  if (block->next && BlockIsFree(block->next))
  {
    Block* next = block->next;
    RemoveFreeLocked(segment, next);
    SetBlockState(block, BlockSize(block) + BlockSize(next), true, BlockDomain(block));
    block->next = next->next;
    if (block->next)
      block->next->prev = block;
    next->magic = 0;
  }

  if (block->prev && BlockIsFree(block->prev))
  {
    Block* previous = block->prev;
    RemoveFreeLocked(segment, previous);
    SetBlockState(previous, BlockSize(previous) + BlockSize(block), true, BlockDomain(previous));
    previous->next = block->next;
    if (previous->next)
      previous->next->prev = previous;
    block->magic = 0;
    block = previous;
  }

  return block;
}

void* AllocFromSegmentLocked(Segment* segment,
                             size_t needed,
                             size_t bytes,
                             size_t alignment,
                             int domain,
                             int owner,
                             const char* tag)
{
  Block* block = FindFreeLocked(segment, needed);
  if (!block)
    return nullptr;

  RemoveFreeLocked(segment, block);
  SplitLocked(segment, block, needed);

  const size_t size = BlockSize(block);
  SetBlockState(block, size, false, domain);
  SetBlockRequested(block, bytes, owner);

  char* data = reinterpret_cast<char*>(block) + kBlockHeader + kPrefixBytes;
  const size_t misaligned = reinterpret_cast<uintptr_t>(data) & (alignment - 1);
  if (misaligned != 0)
    data += alignment - misaligned;

  auto* prefix = reinterpret_cast<AllocPrefix*>(data - kPrefixBytes);
  prefix->magic = kPrefixMagic;
  prefix->block = block;

  const uint64_t canary = kCanary;
  std::memcpy(data + bytes, &canary, sizeof(canary));

  segment->usedBytes += size;
  segment->requestedBytes += bytes;
  if (segment->usedBytes > segment->peakBytes)
    segment->peakBytes = segment->usedBytes;

  g_used[domain].fetch_add(bytes, std::memory_order_relaxed);
  g_allocations.fetch_add(1, std::memory_order_relaxed);
  const uint64_t used = g_used[domain].load(std::memory_order_relaxed);
  uint64_t peak = g_peak[domain].load(std::memory_order_relaxed);
  while (used > peak && !g_peak[domain].compare_exchange_weak(peak, used))
  {
  }

  UpdateTagLocked(tag, bytes);
  if (owner >= 0)
    g_ownerAccount(owner, static_cast<int64_t>(bytes));
  return data;
}

void UnlinkActiveLocked(Segment* segment)
{
  if (segment->prev)
    segment->prev->next = segment->next;
  else
    g_active = segment->next;
  if (segment->next)
    segment->next->prev = segment->prev;
  segment->next = nullptr;
  segment->prev = nullptr;
}

void ReleaseSegmentLocked(Segment* segment)
{
  RangeRemoveLocked(reinterpret_cast<uintptr_t>(segment->base));
  g_segments.fetch_sub(1, std::memory_order_relaxed);
  g_mapped.fetch_sub(segment->mapSize, std::memory_order_relaxed);
  UnmapSegment(segment->base, segment->mapSize, segment->phys);
}

void FreeLocked(void* pointer)
{
  if (!RangeContains(pointer))
  {
    RamLog("free ignored: pointer outside the arena ptr=%p", pointer);
    return;
  }

  auto* prefix = reinterpret_cast<AllocPrefix*>(static_cast<char*>(pointer) - kPrefixBytes);
  if (prefix->magic != kPrefixMagic)
  {
    RamLog("free ignored: bad prefix ptr=%p magic=0x%llx", pointer,
           static_cast<unsigned long long>(prefix->magic));
    return;
  }

  Block* block = prefix->block;
  if (!ValidBlock(block))
  {
    RamLog("free ignored: bad block ptr=%p block=%p magic=0x%llx canary=0x%llx "
           "size=%zu requested=%zu domain=%d",
           pointer, static_cast<void*>(block),
           static_cast<unsigned long long>(block ? block->magic : 0),
           static_cast<unsigned long long>(block ? block->canary : 0), block ? BlockSize(block) : 0,
           block ? BlockRequested(block) : 0, block ? BlockDomain(block) : -1);
    return;
  }

  Segment* segment = block->segment;
  if (!ValidSegment(segment))
  {
    RamLog("free ignored: bad segment ptr=%p", pointer);
    return;
  }

  const size_t requested = BlockRequested(block);
  const int owner = BlockOwner(block);
  uint64_t canary = 0;
  std::memcpy(&canary, static_cast<char*>(pointer) + requested, sizeof(canary));
  if (canary != kCanary)
  {
    RamLog("canary corrupt ptr=%p size=%zu expected=0x%llx actual=0x%llx", pointer, requested,
           static_cast<unsigned long long>(kCanary), static_cast<unsigned long long>(canary));
  }

  const int domain = BlockDomain(block);
  const size_t size = BlockSize(block);
  if (segment->usedBytes >= size)
    segment->usedBytes -= size;
  else
    segment->usedBytes = 0;
  if (segment->requestedBytes >= requested)
    segment->requestedBytes -= requested;
  else
    segment->requestedBytes = 0;
  if (domain >= 0 && domain < PS4_RAM_DOMAIN_COUNT)
    g_used[domain].fetch_sub(requested, std::memory_order_relaxed);
  g_frees.fetch_add(1, std::memory_order_relaxed);

  if (owner >= 0)
    g_ownerAccount(owner, -static_cast<int64_t>(requested));

  SetBlockState(block, size, true, domain);
  SetBlockRequested(block, 0, -1);
  prefix->magic = 0;
  Block* merged = CoalesceLocked(segment, block);
  InsertFreeLocked(segment, merged);

  if (segment->usedBytes == 0)
  {
    UnlinkActiveLocked(segment);
    if (!segment->dedicated && g_cacheCount.load(std::memory_order_relaxed) < CacheLimit())
    {
      segment->cached = 1;
      segment->cacheNext = g_cache;
      g_cache = segment;
      g_cacheCount.fetch_add(1, std::memory_order_relaxed);
    }
    else
    {
      RamLog("release segment base=%p size=%zu dedicated=%u", segment->base, segment->mapSize,
             segment->dedicated);
      ReleaseSegmentLocked(segment);
    }
  }
}

Segment* AcquireSegmentLocked(size_t needed, bool dedicated, const char* tag)
{
  size_t mapSize = SegmentBytes();
  if (dedicated)
  {
    /* Physical direct memory is granted at 64 KiB granularity; rounding a
     * dedicated block to 2 MiB and then to a power of two mapped up to
     * ~2x the requested bytes (e.g. a 6 MiB texture buffer held 8 MiB).
     * Round only to the allocator granularity instead. */
    const size_t raw = kSegmentHeader + needed + kBlockHeader;
    mapSize = AlignUp(raw, 64 * 1024);
    if (mapSize == 0)
      return nullptr;
  }

  const uint64_t mapped = g_mapped.load(std::memory_order_relaxed);
  const uint64_t arenaCap = ArenaCapBytes();
  if (mapped + mapSize > arenaCap)
  {
    RamLog("arena cap reached mapped=%lluKB need=%zuKB cap=%lluKB",
           static_cast<unsigned long long>(mapped / 1024), mapSize / 1024,
           static_cast<unsigned long long>(arenaCap / 1024));
    return nullptr;
  }

  const uint64_t available = AvailableDirect();
  const size_t reserve = ReserveBytes();
  if (available != 0 && available < mapSize + reserve)
  {
    RamLog("direct low available=%lluKB need=%zuKB reserve=%zuKB",
           static_cast<unsigned long long>(available / 1024), mapSize / 1024, reserve / 1024);
    return nullptr;
  }

  Segment* segment = nullptr;
  Segment** link = &g_cache;
  while (*link)
  {
    if ((*link)->mapSize >= mapSize)
    {
      segment = *link;
      *link = segment->cacheNext;
      g_cacheCount.fetch_sub(1, std::memory_order_relaxed);
      segment->cached = 0;
      segment->cacheNext = nullptr;
      break;
    }
    link = &(*link)->cacheNext;
  }

  if (!segment)
  {
    if (static_cast<int>(g_segments.load(std::memory_order_relaxed)) >= kMaxSegments)
    {
      RamLog("segment limit reached limit=%d", kMaxSegments);
      return nullptr;
    }

    void* base = nullptr;
    off_t phys = 0;
    if (!MapSegment(mapSize, kSegmentAlign, &base, &phys))
    {
      RamLog("map failed size=%zuKB dedicated=%u", mapSize / 1024, dedicated ? 1 : 0);
      return nullptr;
    }

    segment = SegmentInit(base, mapSize, phys, dedicated, tag);
    RangeAddLocked(reinterpret_cast<uintptr_t>(base), mapSize);
    g_segments.fetch_add(1, std::memory_order_relaxed);
    g_mapped.fetch_add(mapSize, std::memory_order_relaxed);
    RamLog("map segment base=%p size=%zuKB dedicated=%u direct_free=%lluKB", base, mapSize / 1024,
           dedicated ? 1 : 0, static_cast<unsigned long long>(AvailableDirect() / 1024));
  }
  else
  {
    RamLog("reuse segment base=%p size=%zuKB", segment->base, segment->mapSize / 1024);
  }

  segment->next = g_active;
  segment->prev = nullptr;
  if (g_active)
    g_active->prev = segment;
  g_active = segment;
  return segment;
}

void* AllocLocked(size_t bytes, size_t alignment, unsigned flags, int domain, const char* tag)
{
  if (bytes == 0)
    return nullptr;
  if (flags & PS4_RAM_GPU_READ)
  {
    RamLog("GPU-read request bypasses the CPU arena size=%zu", bytes);
    return nullptr;
  }
  if (alignment < kBlockHeader)
    alignment = kBlockHeader;
  if ((alignment & (alignment - 1)) != 0)
  {
    RamLog("invalid alignment=%zu size=%zu", alignment, bytes);
    return nullptr;
  }
  if (domain < 0 || domain >= PS4_RAM_DOMAIN_COUNT)
    domain = PS4_RAM_DOMAIN_P2;

  const int owner = g_ownerIndex();
  if (owner >= 0)
  {
    int softHit = 0;
    if (!g_ownerAdmit(owner, bytes, &softHit))
    {
      g_failures.fetch_add(1, std::memory_order_relaxed);
      RamLog("owner quota denied owner=%d size=%zu tag=%s", owner, bytes, tag ? tag : "?");
      return nullptr;
    }
    if (softHit != 0)
      RamLog("owner quota soft owner=%d size=%zu tag=%s", owner, bytes, tag ? tag : "?");
  }

  const size_t overhead = kBlockHeader + kPrefixBytes + alignment + sizeof(uint64_t);
  if (bytes > SIZE_MAX - overhead)
    return nullptr;
  size_t needed = AlignUp(overhead + bytes, kBlockHeader);
  if (needed == 0)
    return nullptr;
  /* SplitLocked assigns `needed` to the allocated block, and ValidBlock
   * rejects any block below kMinBlock: a small request (overhead+bytes <
   * 256) used to create a block that every free then reported as "bad
   * block".  Clamp it; the canary at data+bytes still fits. */
  if (needed < kMinBlock)
    needed = kMinBlock;

  for (Segment* segment = g_active; segment; segment = segment->next)
  {
    if (void* pointer =
            AllocFromSegmentLocked(segment, needed, bytes, alignment, domain, owner, tag))
      return pointer;
  }

  const bool dedicated = kSegmentHeader + needed > SegmentBytes();
  Segment* segment = AcquireSegmentLocked(needed, dedicated, tag);
  if (!segment)
  {
    g_failures.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
  }

  void* pointer = AllocFromSegmentLocked(segment, needed, bytes, alignment, domain, owner, tag);
  if (!pointer)
  {
    g_failures.fetch_add(1, std::memory_order_relaxed);
    RamLog("fresh segment could not satisfy size=%zu needed=%zu", bytes, needed);
  }
  return pointer;
}

void EnsureInit()
{
  if (!g_initialized.load(std::memory_order_acquire))
    PS4RamHeapInit();
}

void ReleaseCacheLocked()
{
  while (g_cache)
  {
    Segment* segment = g_cache;
    g_cache = segment->cacheNext;
    segment->cacheNext = nullptr;
    g_cacheCount.fetch_sub(1, std::memory_order_relaxed);
    RamLog("trim cached segment base=%p size=%zuKB", segment->base, segment->mapSize / 1024);
    ReleaseSegmentLocked(segment);
    g_trimmed.fetch_add(1, std::memory_order_relaxed);
  }
  g_cacheCount.store(0, std::memory_order_relaxed);
}

} // namespace

void PS4OwnerHooksInstall(PS4OwnerIndexFn index, PS4OwnerAdmitFn admit, PS4OwnerAccountFn account)
{
  g_ownerIndex = index != nullptr ? index : NoOwnerIndex;
  g_ownerAdmit = admit != nullptr ? admit : AdmitAnyOwner;
  g_ownerAccount = account != nullptr ? account : IgnoreOwnerAccount;
}

extern "C" void PS4RamHeapInit()
{
  bool expected = false;
  if (!g_initialized.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
    return;

#if PS4_DIAG
#if defined(__ORBIS__)
  (void)std::rename("/data/kodi/ram.log", "/data/kodi/ram.old.log");
#endif
  RamLog("policy flex_floor=%dMB flex_critical=%dMB threshold=%dKB", Policy().floorMb,
         Policy().criticalMb, static_cast<int>(HeapThresholdBytes() / 1024));
  RamLog("init segment_mb=%d cache=%d reserve_mb=%d threshold_kb=%d direct_free=%lluKB "
         "flex_free=%lluKB",
         SegmentMegabytes(), CacheLimit(), static_cast<int>(ReserveBytes() / (1024 * 1024)),
         static_cast<int>(HeapThresholdBytes() / 1024),
         static_cast<unsigned long long>(AvailableDirect() / 1024),
         static_cast<unsigned long long>(AvailableFlexible() / 1024));
  RamLog("arena cap=%lluKB direct_total=%lluKB reserve=%lluKB",
         static_cast<unsigned long long>(ArenaCapBytes() / 1024),
         static_cast<unsigned long long>(DirectTotal() / 1024),
         static_cast<unsigned long long>(ReserveBytes() / 1024));
#endif

  /* Publish the marker as an environment variable so code that checks the
   * environment before /data is mounted still sees the heap enabled. */
  if (std::getenv("PS4_RAM_HEAP") == nullptr && access("/data/kodi/ram-heap", F_OK) == 0)
  {
    setenv("PS4_RAM_HEAP", "1", 1);
    g_heapEnabled.store(1, std::memory_order_relaxed);
  }
}

extern "C" void PS4RamHeapShutdown()
{
  MutexGuard lock(g_mutex);
  ps4_ram_log_stats("shutdown");

  ReleaseCacheLocked();

  Segment* segment = g_active;
  while (segment)
  {
    Segment* next = segment->next;
    if (segment->usedBytes == 0)
    {
      UnlinkActiveLocked(segment);
      RamLog("shutdown release empty segment base=%p size=%zuKB", segment->base,
             segment->mapSize / 1024);
      ReleaseSegmentLocked(segment);
    }
    segment = next;
  }
}

extern "C" void* ps4_ram_alloc(size_t bytes, const char* tag)
{
  const int hint = ps4_ram_alloc_domain(bytes);
  return ps4_ram_alloc_ex(bytes, tag, PS4_RAM_DEFAULT, hint >= 0 ? hint : PS4_RAM_DOMAIN_P2);
}

extern "C" void ps4_ram_set_thread_domain(int domain)
{
  if (domain < 0 || domain >= PS4_RAM_DOMAIN_COUNT)
  {
    g_hintDomain.store(-1, std::memory_order_relaxed);
    g_hintThread.store(0, std::memory_order_relaxed);
    return;
  }
  g_hintThread.store(CurrentThreadToken(), std::memory_order_relaxed);
  g_hintDomain.store(domain, std::memory_order_relaxed);
}

extern "C" int ps4_ram_get_thread_domain()
{
  const int domain = g_hintDomain.load(std::memory_order_relaxed);
  if (domain < 0)
    return -1;
  return g_hintThread.load(std::memory_order_relaxed) == CurrentThreadToken() ? domain : -1;
}

extern "C" int ps4_ram_alloc_domain(size_t bytes)
{
  if (bytes < kHintMinBytes)
    return -1;
  return ps4_ram_get_thread_domain();
}

extern "C" uint64_t ps4_ram_available_flexible()
{
  return SampleRoute(g_flexSample, AvailableFlexible, kFlexSampleTtlUs);
}

extern "C" uint64_t ps4_ram_available_direct()
{
  return SampleRoute(g_directSample, AvailableDirect, kDirectSampleTtlUs);
}

/* Single decision point: explicit hint first, then flex pressure, then the
 * size threshold.  Returns -1 to stay in flex. */
extern "C" int ps4_ram_choose_domain(size_t bytes, int hint)
{
  if (hint >= 0 && hint < PS4_RAM_DOMAIN_COUNT)
    return hint;
  if (!ps4_heap_enabled())
    return -1;

  /* Flex pressure outranks the small-size shortcut: at/below the critical
   * floor even a 96-byte allocation must leave the flexible pool, because
   * libc malloc there returns null and operator new turns that into an
   * uncaught bad_alloc (2026-12-10 repository-update crash, flex=16 MB with
   * 4.2 GB still free in the direct arena).  The availability sample is
   * cached (50 ms), so this stays off the kernel on the hot path. */
  const uint64_t flex = ps4_ram_available_flexible();
  const uint64_t critical = static_cast<uint64_t>(Policy().criticalMb) * 1024ULL * 1024ULL;
  if (flex <= critical)
    return PS4_RAM_DOMAIN_P2;
  // Preserve headroom for add-on worker stacks and C libraries before
  // the critical threshold. Keep tiny C++ objects in libc until then.
  if (bytes >= 4096 && flex <= static_cast<uint64_t>(Policy().floorMb) * 1024ULL * 1024ULL)
    return PS4_RAM_DOMAIN_P2;

  /* Small allocations stay in libc while flex is healthy: the arena's
   * 64-byte header plus the canary would add more overhead than the
   * allocation itself. */
  if (bytes < kHintMinBytes)
    return -1;

  const uint64_t floorBytes = static_cast<uint64_t>(Policy().floorMb) * 1024ULL * 1024ULL;
  if (bytes >= HeapThresholdBytes())
    return PS4_RAM_DOMAIN_P2;
  if (flex <= floorBytes + bytes)
    return PS4_RAM_DOMAIN_P2;
  return -1;
}

extern "C" void* ps4_ram_alloc_ex(size_t bytes, const char* tag, unsigned flags, int domain)
{
  EnsureInit();
  MutexGuard lock(g_mutex);
  return AllocLocked(bytes, kBlockHeader, flags, domain, tag);
}

extern "C" void* ps4_ram_alloc_aligned(
    size_t bytes, size_t alignment, const char* tag, unsigned flags, int domain)
{
  EnsureInit();
  MutexGuard lock(g_mutex);
  return AllocLocked(bytes, alignment, flags, domain, tag);
}

extern "C" void* ps4_ram_realloc(void* pointer, size_t bytes, const char* tag)
{
  if (!pointer)
    return ps4_ram_alloc(bytes, tag);
  if (bytes == 0)
  {
    ps4_ram_free(pointer);
    return nullptr;
  }

  EnsureInit();
  MutexGuard lock(g_mutex);

  if (!RangeContains(pointer))
  {
    RamLog("realloc ignored: pointer outside the arena ptr=%p", pointer);
    return nullptr;
  }

  auto* prefix = reinterpret_cast<AllocPrefix*>(static_cast<char*>(pointer) - kPrefixBytes);
  if (prefix->magic != kPrefixMagic)
  {
    RamLog("realloc ignored: bad prefix ptr=%p", pointer);
    return nullptr;
  }

  Block* block = prefix->block;
  if (!ValidBlock(block))
  {
    RamLog("realloc ignored: bad block ptr=%p", pointer);
    return nullptr;
  }

  Segment* segment = block->segment;
  if (!ValidSegment(segment))
  {
    RamLog("realloc ignored: bad segment ptr=%p", pointer);
    return nullptr;
  }

  const size_t oldBytes = BlockRequested(block);
  const int owner = BlockOwner(block);
  const size_t capacity = static_cast<size_t>(reinterpret_cast<char*>(block) + BlockSize(block) -
                                              (static_cast<char*>(pointer) + sizeof(uint64_t)));
  if (bytes <= capacity)
  {
    const int domain = BlockDomain(block);
    if (bytes > oldBytes && owner >= 0)
    {
      int softHit = 0;
      if (!g_ownerAdmit(owner, bytes - oldBytes, &softHit))
      {
        g_failures.fetch_add(1, std::memory_order_relaxed);
        RamLog("owner quota denied realloc owner=%d old=%zu new=%zu", owner, oldBytes, bytes);
        return nullptr;
      }
      if (softHit != 0)
        RamLog("owner quota soft realloc owner=%d old=%zu new=%zu", owner, oldBytes, bytes);
    }
    if (bytes >= oldBytes)
      segment->requestedBytes += bytes - oldBytes;
    else
      segment->requestedBytes -= oldBytes - bytes;
    if (domain >= 0 && domain < PS4_RAM_DOMAIN_COUNT)
    {
      if (bytes >= oldBytes)
        g_used[domain].fetch_add(bytes - oldBytes, std::memory_order_relaxed);
      else
        g_used[domain].fetch_sub(oldBytes - bytes, std::memory_order_relaxed);
    }
    if (owner >= 0)
      g_ownerAccount(owner, static_cast<int64_t>(bytes) - static_cast<int64_t>(oldBytes));
    SetBlockRequested(block, bytes, owner);
    const uint64_t canary = kCanary;
    std::memcpy(static_cast<char*>(pointer) + bytes, &canary, sizeof(canary));
    return pointer;
  }

  const int domain = BlockDomain(block);
  unsigned flags = PS4_RAM_DEFAULT;
  lock.Unlock();

  void* grown = ps4_ram_alloc_ex(bytes, tag, flags, domain);
  if (!grown)
    return nullptr;
  std::memcpy(grown, pointer, oldBytes);
  ps4_ram_free(pointer);
  return grown;
}

extern "C" void ps4_ram_free(void* pointer)
{
  if (!pointer)
    return;
  EnsureInit();
  MutexGuard lock(g_mutex);
  FreeLocked(pointer);
}

extern "C" size_t ps4_ram_usable_size(const void* pointer)
{
  if (!pointer || !RangeContains(pointer))
    return 0;

  const auto* prefix =
      reinterpret_cast<const AllocPrefix*>(static_cast<const char*>(pointer) - kPrefixBytes);
  if (prefix->magic != kPrefixMagic)
    return 0;
  const Block* block = prefix->block;
  if (!ValidBlock(block))
    return 0;
  const size_t offset =
      static_cast<size_t>(static_cast<const char*>(pointer) - reinterpret_cast<const char*>(block));
  const size_t size = BlockSize(block);
  return size > offset + sizeof(uint64_t) ? size - offset - sizeof(uint64_t) : 0;
}

extern "C" bool ps4_ram_owns(const void* pointer)
{
  return pointer && RangeContains(pointer);
}

extern "C" void ps4_ram_trim()
{
  EnsureInit();
  MutexGuard lock(g_mutex);

  ReleaseCacheLocked();

  Segment* segment = g_active;
  while (segment)
  {
    Segment* next = segment->next;
    if (segment->usedBytes == 0)
    {
      UnlinkActiveLocked(segment);
      RamLog("trim empty segment base=%p size=%zuKB", segment->base, segment->mapSize / 1024);
      ReleaseSegmentLocked(segment);
      g_trimmed.fetch_add(1, std::memory_order_relaxed);
    }
    segment = next;
  }

  ps4_ram_log_stats("trim");
}

extern "C" size_t ps4_ram_used(int domain)
{
  if (domain >= 0 && domain < PS4_RAM_DOMAIN_COUNT)
    return g_used[domain].load(std::memory_order_relaxed);
  size_t total = 0;
  for (const auto& used : g_used)
    total += used.load(std::memory_order_relaxed);
  return total;
}

extern "C" size_t ps4_ram_mapped()
{
  return g_mapped.load(std::memory_order_relaxed);
}

extern "C" size_t ps4_ram_arena_cap()
{
  return static_cast<size_t>(ArenaCapBytes());
}

extern "C" int ps4_ram_segment_count()
{
  return static_cast<int>(g_segments.load(std::memory_order_relaxed));
}

extern "C" void ps4_ram_log_stats(const char* reason)
{
#if !PS4_DIAG
  (void)reason;
#else
  RamLog("stats reason=%s used=%zuKB mapped=%zuKB cap=%zuKB segments=%d cache=%d allocs=%llu "
         "frees=%llu failures=%llu trimmed=%llu direct_free=%lluKB flex_free=%lluKB",
         reason ? reason : "?", ps4_ram_used(-1) / 1024, ps4_ram_mapped() / 1024,
         ps4_ram_arena_cap() / 1024, ps4_ram_segment_count(),
         g_cacheCount.load(std::memory_order_relaxed),
         static_cast<unsigned long long>(g_allocations.load(std::memory_order_relaxed)),
         static_cast<unsigned long long>(g_frees.load(std::memory_order_relaxed)),
         static_cast<unsigned long long>(g_failures.load(std::memory_order_relaxed)),
         static_cast<unsigned long long>(g_trimmed.load(std::memory_order_relaxed)),
         static_cast<unsigned long long>(AvailableDirect() / 1024),
         static_cast<unsigned long long>(AvailableFlexible() / 1024));

  for (int domain = 0; domain < PS4_RAM_DOMAIN_COUNT; ++domain)
  {
    RamLog("domain=%d used=%zuKB peak=%zuKB", domain,
           g_used[domain].load(std::memory_order_relaxed) / 1024,
           g_peak[domain].load(std::memory_order_relaxed) / 1024);
  }
#endif
}

extern "C" void ps4_ram_log_tags(const char* reason)
{
#if !PS4_DIAG
  (void)reason;
#else
  /* Copy and reset the window under the lock, then log outside it: the
   * diagnostic write must not stall operator new. */
  TagStat snapshot[kMaxTagStats];
  int count = 0;
  {
    MutexGuard lock(g_mutex);
    count = g_tagCount;
    for (int i = 0; i < count; ++i)
    {
      snapshot[i] = g_tagStats[i];
      g_tagStats[i].windowBytes = 0;
      g_tagStats[i].windowAllocs = 0;
    }
  }

  RamLog("tags reason=%s count=%d", reason ? reason : "?", count);
  for (int rank = 0; rank < 12; ++rank)
  {
    int best = -1;
    for (int i = 0; i < count; ++i)
    {
      if (snapshot[i].windowAllocs == 0)
        continue;
      if (best < 0 || snapshot[i].windowBytes > snapshot[best].windowBytes)
        best = i;
    }
    if (best < 0)
      break;
    const TagStat& entry = snapshot[best];
    RamLog("tag \"%s\" window=%lluKB window_allocs=%llu total=%lluKB allocs=%llu", entry.tag,
           static_cast<unsigned long long>(entry.windowBytes / 1024),
           static_cast<unsigned long long>(entry.windowAllocs),
           static_cast<unsigned long long>(entry.bytes / 1024),
           static_cast<unsigned long long>(entry.allocs));
    snapshot[best].windowBytes = 0;
    snapshot[best].windowAllocs = 0;
  }
#endif
}

extern "C" bool ps4_heap_enabled()
{
#if defined(__ORBIS__)
  // Global constructors run before the platform and the profile are ready.
  if (!g_initialized.load(std::memory_order_acquire))
    return false;
#endif
  const int cached = g_heapEnabled.load(std::memory_order_relaxed);
  if (cached >= 0)
    return cached > 0;

  /* Direct memory is the generic default: flexible memory is the scarce,
   * shared pool (libc, pthread stacks, mspaces).  Opt out with
   * PS4_RAM_HEAP=0 or /data/kodi/ram-heap-off for an A/B run. */
  bool enabled = true;
  if (const char* env = std::getenv("PS4_RAM_HEAP"))
  {
    enabled = env[0] != '\0' && std::strcmp(env, "0") != 0;
    g_heapEnabled.store(enabled ? 1 : 0, std::memory_order_relaxed);
    return enabled;
  }

  /* Do not cache before /data is mounted: the opt-out marker would be
   * missed for the whole process.  This window is a few early allocations. */
  if (access("/data/kodi", F_OK) == 0)
  {
    enabled = access("/data/kodi/ram-heap-off", F_OK) != 0;
    g_heapEnabled.store(enabled ? 1 : 0, std::memory_order_relaxed);
  }
  return enabled;
}

extern "C" void* ps4_heap_alloc(size_t bytes, const char* tag)
{
  if (bytes == 0)
    bytes = 1;
  /* Common path: small objects belong in libc while flex is healthy.  The
   * domain decision reads only the cached 50 ms flex sample; when flex is
   * at/below critical the arena takes the allocation instead.  If libc
   * malloc still fails (sample raced a burst), the arena is the rescue
   * before the caller sees null and operator new throws. */
  if (bytes < kHintMinBytes)
  {
    if (ps4_ram_choose_domain(bytes, -1) >= 0)
    {
      if (void* pointer =
              ps4_ram_alloc_ex(bytes, tag, PS4_RAM_DEFAULT, PS4_RAM_DOMAIN_P2))
        return pointer;
    }
    void* pointer = std::malloc(bytes);
    if (pointer == nullptr)
      pointer = ps4_ram_alloc_ex(bytes, tag, PS4_RAM_DEFAULT, PS4_RAM_DOMAIN_P2);
    return pointer;
  }

  const int domain = ps4_ram_choose_domain(bytes, ps4_ram_alloc_domain(bytes));
  if (domain >= 0)
  {
    const uint64_t available = ps4_ram_available_direct();
    if (available == 0 || available > ReserveBytes() + SegmentBytes())
    {
      if (void* pointer = ps4_ram_alloc_ex(bytes, tag, PS4_RAM_DEFAULT, domain))
        return pointer;
    }
  }

  return std::malloc(bytes);
}

extern "C" void* ps4_heap_alloc_aligned(size_t bytes, size_t alignment, const char* tag)
{
  if (bytes == 0)
    bytes = 1;
  if (bytes < kHintMinBytes)
  {
    /* Same flex-pressure rule as ps4_heap_alloc: divert to the arena at the
     * critical floor, and rescue a failed posix_memalign there too. */
    if (ps4_ram_choose_domain(bytes, -1) >= 0)
    {
      if (void* pointer = ps4_ram_alloc_aligned(bytes, alignment, tag, PS4_RAM_DEFAULT,
                                                 PS4_RAM_DOMAIN_P2))
        return pointer;
    }
    void* pointer = nullptr;
    if (posix_memalign(&pointer, alignment < sizeof(void*) ? sizeof(void*) : alignment, bytes) !=
        0)
      return ps4_ram_alloc_aligned(bytes, alignment, tag, PS4_RAM_DEFAULT, PS4_RAM_DOMAIN_P2);
    return pointer;
  }

  const int domain = ps4_ram_choose_domain(bytes, ps4_ram_alloc_domain(bytes));
  if (domain >= 0)
  {
    const uint64_t available = ps4_ram_available_direct();
    if (available == 0 || available > ReserveBytes() + SegmentBytes())
    {
      if (void* pointer = ps4_ram_alloc_aligned(bytes, alignment, tag, PS4_RAM_DEFAULT, domain))
        return pointer;
    }
  }

  void* pointer = nullptr;
  if (posix_memalign(&pointer, alignment < sizeof(void*) ? sizeof(void*) : alignment, bytes) != 0)
    return nullptr;
  return pointer;
}

extern "C" void* ps4_heap_realloc(void* pointer, size_t bytes, const char* tag)
{
  if (!pointer)
    return ps4_heap_alloc(bytes, tag);
  if (bytes == 0)
  {
    ps4_heap_free(pointer);
    return nullptr;
  }

  if (ps4_ram_owns(pointer))
    return ps4_ram_realloc(pointer, bytes, tag);

  return std::realloc(pointer, bytes);
}

extern "C" void ps4_heap_free(void* pointer)
{
  if (!pointer)
    return;
  if (ps4_ram_owns(pointer))
    ps4_ram_free(pointer);
  else
    std::free(pointer);
}

extern "C" size_t ps4_heap_usable_size(const void* pointer)
{
  return ps4_ram_usable_size(pointer);
}
