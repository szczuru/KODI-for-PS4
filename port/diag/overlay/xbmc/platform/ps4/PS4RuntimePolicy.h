// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <atomic>
#include <cstdint>

namespace PS4Runtime
{
inline std::atomic<bool> stopping{false};

// A socket callback can run inside libcurl. Never call back into the
// session manager there. CheckIdle consumes these hints on the next tick.
inline std::atomic<int> socketHighWater{192};
inline std::atomic<int> peakSocket{-1};
inline std::atomic<unsigned> socketFailures{0};

constexpr uint64_t DescriptorTarget(uint64_t current, uint64_t hard, uint64_t selectCapacity)
{
  const uint64_t target = hard < selectCapacity ? hard : selectCapacity;
  return current < target ? target : current;
}
constexpr uint64_t MiB = 1024ULL * 1024;

// Adapted from washaka81/KODI-for-PS4 0.1.6. Reserve native headroom
// separately because thread stacks and sockets cannot use the direct arena.
constexpr bool CanInstall(uint64_t package, uint64_t flex, uint64_t direct)
{
  if (flex < 12 * MiB)
    return false;
  // Subtract before dividing to avoid wrapping on an untrusted package size.
  const uint64_t native = flex - 12 * MiB;
  const uint64_t usable = direct > UINT64_MAX - native ? UINT64_MAX : direct + native;
  return usable >= 8 * MiB && package <= (usable - 4 * MiB) / 3;
}

// The system reports total direct memory. Count only the part still
// available for arena growth and leave room for graphics allocations.
constexpr uint64_t InstallDirect(uint64_t freeBytes, uint64_t cap, uint64_t mapped)
{
  if (cap <= mapped || freeBytes <= 256 * MiB)
    return 0;
  const uint64_t spare = freeBytes - 256 * MiB;
  return spare < cap - mapped ? spare : cap - mapped;
}
} // namespace PS4Runtime
