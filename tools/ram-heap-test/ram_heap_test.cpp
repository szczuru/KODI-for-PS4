// Host test for the PS4 segmented RAM heap.  Build and run with ASan/UBSan:
//   ./scripts/test-ram-heap.sh
//
// The test exercises the allocator contract that the console build relies on:
// alignment, canaries, coalescing, realloc across blocks, ownership and trim.

#include "PS4RamHeap.h"
#include "PS4VideoMemory.h"

#include "PS4OwnerHooks.h"

#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <thread>
#include <vector>

namespace {

struct Allocation {
  void *pointer{nullptr};
  size_t size{0};
  uint8_t pattern{0};
};

void Fill(const Allocation &allocation) {
  auto *bytes = static_cast<uint8_t *>(allocation.pointer);
  std::memset(bytes, allocation.pattern, allocation.size);
}

void Verify(const Allocation &allocation) {
  const auto *bytes = static_cast<const uint8_t *>(allocation.pointer);
  for (size_t i = 0; i < allocation.size; ++i) {
    if (bytes[i] != allocation.pattern) {
      std::fprintf(stderr,
                   "pattern mismatch at %zu/%zu: got 0x%02x expected 0x%02x\n",
                   i, allocation.size, bytes[i], allocation.pattern);
      std::abort();
    }
  }
}

void CheckAlignment(const void *pointer, size_t alignment) {
  assert(reinterpret_cast<uintptr_t>(pointer) % alignment == 0);
}

void BasicTest() {
  assert(ps4_ram_arena_cap() >= 512ULL * 1024ULL * 1024ULL);

  void *block = ps4_ram_alloc(1024 * 1024, "basic");
  assert(block != nullptr);
  assert(ps4_ram_owns(block));
  CheckAlignment(block, 64);
  assert(ps4_ram_usable_size(block) >= 1024 * 1024);
  std::memset(block, 0xA5, 1024 * 1024);
  ps4_ram_free(block);

  void *libcBlock = std::malloc(128);
  assert(libcBlock != nullptr);
  assert(!ps4_ram_owns(libcBlock));
  ps4_heap_free(libcBlock);
}

void AlignmentTest() {
  const size_t alignments[] = {
      64, 128, 256, 1024, 4096, 64 * 1024, 2 * 1024 * 1024};
  for (const size_t alignment : alignments) {
    void *block = ps4_ram_alloc_aligned(1024 * 1024 + 13, alignment, "aligned",
                                        PS4_RAM_DEFAULT, PS4_RAM_DOMAIN_P1);
    assert(block != nullptr);
    CheckAlignment(block, alignment);
    std::memset(block, 0x5A, 1024 * 1024 + 13);
    ps4_ram_free(block);
  }
}

void ReallocTest() {
  void *block = ps4_ram_alloc(64 * 1024, "realloc");
  assert(block != nullptr);
  std::memset(block, 0x11, 64 * 1024);

  void *grown = ps4_ram_realloc(block, 8 * 1024 * 1024, "realloc-grow");
  assert(grown != nullptr);
  const auto *bytes = static_cast<const uint8_t *>(grown);
  for (size_t i = 0; i < 64 * 1024; ++i)
    assert(bytes[i] == 0x11);

  std::memset(grown, 0x11, 8 * 1024 * 1024);
  void *shrunk = ps4_ram_realloc(grown, 128 * 1024, "realloc-shrink");
  assert(shrunk != nullptr);
  const auto *shrunkBytes = static_cast<const uint8_t *>(shrunk);
  for (size_t i = 0; i < 128 * 1024; ++i)
    assert(shrunkBytes[i] == 0x11);

  ps4_ram_free(shrunk);
}

void FragmentationTest() {
  std::vector<Allocation> allocations;
  allocations.reserve(512);

  for (int i = 0; i < 512; ++i) {
    Allocation allocation;
    allocation.size = 256 * 1024 + static_cast<size_t>(i % 7) * 4096;
    allocation.pattern = static_cast<uint8_t>(i & 0xFF);
    allocation.pointer = ps4_ram_alloc(allocation.size, "frag");
    assert(allocation.pointer != nullptr);
    Fill(allocation);
    allocations.push_back(allocation);
  }

  for (size_t i = 0; i < allocations.size(); i += 2) {
    ps4_ram_free(allocations[i].pointer);
    allocations[i].pointer = nullptr;
  }

  for (size_t i = 0; i < allocations.size(); ++i) {
    if (allocations[i].pointer)
      Verify(allocations[i]);
  }

  for (int i = 0; i < 256; ++i) {
    void *block = ps4_ram_alloc(512 * 1024, "frag-refill");
    assert(block != nullptr);
    std::memset(block, 0x77, 512 * 1024);
    ps4_ram_free(block);
  }

  for (size_t i = 1; i < allocations.size(); i += 2) {
    Verify(allocations[i]);
    ps4_ram_free(allocations[i].pointer);
  }
}

void RandomTest() {
  std::mt19937_64 generator(0xC0FFEE);
  std::uniform_int_distribution<size_t> sizeDistribution(1, 256 * 1024);
  std::uniform_int_distribution<int> operationDistribution(0, 3);

  std::vector<Allocation> live;
  live.reserve(2048);

  for (int step = 0; step < 8000; ++step) {
    const int operation = operationDistribution(generator);
    if (operation == 0 || live.empty()) {
      Allocation allocation;
      allocation.size = sizeDistribution(generator);
      allocation.pattern = static_cast<uint8_t>(step & 0xFF);
      allocation.pointer = ps4_ram_alloc(allocation.size, "random");
      assert(allocation.pointer != nullptr);
      CheckAlignment(allocation.pointer, 64);
      Fill(allocation);
      live.push_back(allocation);
    } else if (operation == 1) {
      const size_t index = generator() % live.size();
      Verify(live[index]);
      ps4_ram_free(live[index].pointer);
      live[index] = live.back();
      live.pop_back();
    } else if (operation == 2) {
      const size_t index = generator() % live.size();
      Verify(live[index]);
      const size_t newSize = sizeDistribution(generator);
      void *grown =
          ps4_ram_realloc(live[index].pointer, newSize, "random-realloc");
      assert(grown != nullptr);
      live[index].pointer = grown;
      if (newSize > live[index].size) {
        const auto *bytes = static_cast<const uint8_t *>(grown);
        for (size_t i = 0; i < live[index].size; ++i)
          assert(bytes[i] == live[index].pattern);
      }
      live[index].size = newSize;
      Fill(live[index]);
    } else {
      const size_t index = generator() % live.size();
      Verify(live[index]);
    }
  }

  for (const Allocation &allocation : live) {
    Verify(allocation);
    ps4_ram_free(allocation.pointer);
  }
}

void ConcurrencyTest() {
  std::atomic<bool> start{false};
  std::vector<std::thread> threads;
  for (int thread = 0; thread < 4; ++thread) {
    threads.emplace_back([&start, thread]() {
      while (!start.load(std::memory_order_acquire)) {
      }
      for (int step = 0; step < 2000; ++step) {
        const size_t size = 1024 + ((step * 37 + thread * 11) % (256 * 1024));
        void *block = ps4_ram_alloc(size, "thread");
        assert(block != nullptr);
        std::memset(block, thread, size);
        ps4_ram_free(block);
      }
    });
  }
  start.store(true, std::memory_order_release);
  for (auto &thread : threads)
    thread.join();
}

void TrimTest() {
  void *block = ps4_ram_alloc(2 * 1024 * 1024, "trim");
  assert(block != nullptr);
  ps4_ram_free(block);

  const size_t mappedBefore = ps4_ram_mapped();
  ps4_ram_trim();
  const size_t mappedAfter = ps4_ram_mapped();
  assert(mappedAfter <= mappedBefore);
  assert(ps4_ram_used(-1) == 0);
}

// Regression (2026-12-10 console crash): a 96-byte std::string growth in a
// repository-update worker threw bad_alloc and terminated the process with
// flex exhausted at 16 MB while the direct arena had 4.2 GB free.  Small
// allocations must divert to the arena when flex is at/below the critical
// floor instead of returning -1/staying in libc.  On the host the flexible
// stub reports 0 available, which is always <= critical.
void FlexPressureTest() {
  assert(ps4_ram_choose_domain(96, -1) == PS4_RAM_DOMAIN_P2);

  void *small = ps4_heap_alloc(96, "heap-flex-pressure");
  assert(small != nullptr);
  assert(ps4_ram_owns(small));
  std::memset(small, 0x5C, 96);
  ps4_heap_free(small);

  void *aligned = ps4_heap_alloc_aligned(96, 64, "heap-flex-pressure-aligned");
  assert(aligned != nullptr);
  assert(ps4_ram_owns(aligned));
  CheckAlignment(aligned, 64);
  std::memset(aligned, 0x6C, 96);
  ps4_heap_free(aligned);
}

void HeapFacadeTest() {
  void *small = ps4_heap_alloc(1024, "heap-small");
  assert(small != nullptr);
  std::memset(small, 0x33, 1024);
  ps4_heap_free(small);

  void *large = ps4_heap_alloc(1024 * 1024, "heap-large");
  assert(large != nullptr);
  assert(ps4_ram_owns(large));
  std::memset(large, 0x44, 1024 * 1024);
  ps4_heap_free(large);

  void *aligned = ps4_heap_alloc_aligned(256 * 1024, 4096, "heap-aligned");
  assert(aligned != nullptr);
  assert(ps4_ram_owns(aligned));
  CheckAlignment(aligned, 4096);
  ps4_heap_free(aligned);
}

int g_ownerIndex = -1;
uint64_t g_ownerBytes = 0;
uint64_t g_ownerHard = 0;

int TestOwnerIndex() {
  return g_ownerIndex;
}

int TestOwnerAdmit(int owner, uint64_t bytes, int *softHit) {
  if (softHit)
    *softHit = 0;
  if (owner < 0)
    return 1;
  return g_ownerHard == 0 || g_ownerBytes + bytes <= g_ownerHard ? 1 : 0;
}

void TestOwnerAccount(int owner, int64_t bytes) {
  if (owner < 0)
    return;
  if (bytes >= 0)
    g_ownerBytes += static_cast<uint64_t>(bytes);
  else {
    const uint64_t released = static_cast<uint64_t>(-bytes);
    g_ownerBytes = released >= g_ownerBytes ? 0 : g_ownerBytes - released;
  }
}

void OwnerQuotaTest() {
  PS4OwnerHooksInstall(TestOwnerIndex, TestOwnerAdmit, TestOwnerAccount);
  g_ownerIndex = 0;
  g_ownerBytes = 0;
  g_ownerHard = 1024 * 1024;

  void *accepted = ps4_ram_alloc(512 * 1024, "owner-accepted");
  assert(accepted != nullptr);
  assert(g_ownerBytes == 512 * 1024);

  void *denied = ps4_ram_alloc(2 * 1024 * 1024, "owner-denied");
  assert(denied == nullptr);
  assert(g_ownerBytes == 512 * 1024);

  ps4_ram_free(accepted);
  assert(g_ownerBytes == 0);

  g_ownerIndex = -1;
  g_ownerHard = 0;
  PS4OwnerHooksInstall(nullptr, nullptr, nullptr);
}

} // namespace

int main() {
  setenv("PS4_RAM_SEGMENT_MB", "4", 1);
  setenv("PS4_RAM_CACHE_SEGMENTS", "2", 1);
  setenv("PS4_RAM_QUIET", "1", 1);
  setenv("PS4_RAM_HEAP", "1", 1);
  setenv("PS4_RAM_HEAP_KB", "64", 1);

  PS4RamHeapInit();
  BasicTest();
  AlignmentTest();
  ReallocTest();
  FragmentationTest();
  RandomTest();
  ConcurrencyTest();
  TrimTest();
  FlexPressureTest();
  HeapFacadeTest();
  OwnerQuotaTest();

  const size_t baseline = ps4_ram_used(PS4_RAM_DOMAIN_P3);
  constexpr size_t plane = 1920 * 1088;
  void* planes[16]{};
  for (size_t alignment : {0, 3, 32, 4096})
    assert(!PS4VideoMemory::TryAllocate(&planes[0], alignment, plane));
  assert(!PS4VideoMemory::TryAllocate(&planes[0], 64, 0));
  void* coefficients = nullptr;
  assert(PS4VideoMemory::TryAllocate(&coefficients, 64, 4096));
  assert(ps4_ram_owns(coefficients) && reinterpret_cast<uintptr_t>(coefficients) % 64 == 0);
  ps4_ram_free(coefficients);
  assert(ps4_ram_used(PS4_RAM_DOMAIN_P3) == baseline);
  assert(!PS4VideoMemory::TryAllocate(&planes[0], 64, SIZE_MAX));
  assert(!planes[0]);
  for (auto& p : planes)
  {
    assert(PS4VideoMemory::TryAllocate(&p, 64, plane));
    assert(ps4_ram_owns(p) && reinterpret_cast<uintptr_t>(p) % 64 == 0);
    std::memset(p, 0x55, plane);
  }
  assert(ps4_ram_used(PS4_RAM_DOMAIN_P3) >= baseline + 16 * plane);
  void* grown = ps4_ram_realloc(planes[0], plane * 2, "av-realloc");
  assert(grown && ps4_ram_owns(grown));
  assert(static_cast<unsigned char*>(grown)[plane - 1] == 0x55);
  planes[0] = grown;
  for (auto p : planes)
    ps4_ram_free(p);
  assert(ps4_ram_used(PS4_RAM_DOMAIN_P3) == baseline);

  ps4_ram_log_stats("test-end");
  PS4RamHeapShutdown();

  std::printf("ram-heap host test: PASS\n");
  return 0;
}
