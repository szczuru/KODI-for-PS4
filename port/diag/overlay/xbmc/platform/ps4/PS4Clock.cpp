// SPDX-License-Identifier: GPL-2.0-or-later
// Adapted from washaka81/KODI-for-PS4 v0.1.6-alpha-1, PlatformFreebsd.cpp.
#include <cerrno>
#include <cstdint>
#include <time.h>

#if defined(__ORBIS__)
#include <orbis/libkernel.h>
#else
extern "C" uint64_t sceKernelGetProcessTime();
#endif

extern "C" int __real_clock_gettime(clockid_t, timespec*);
extern "C" int __real_clock_nanosleep(clockid_t, int, const timespec*, timespec*);

namespace
{
bool IsMonotonic(clockid_t id)
{
  if (id == CLOCK_MONOTONIC)
    return true;
#ifdef CLOCK_MONOTONIC_RAW
  if (id == CLOCK_MONOTONIC_RAW)
    return true;
#endif
#ifdef CLOCK_MONOTONIC_COARSE
  if (id == CLOCK_MONOTONIC_COARSE)
    return true;
#endif
  return false;
}

// Use the same elapsed time as Kodi's Orbis frame pacing for both sides
// of a deadline. Keep wall time, file timestamps and CPU clocks untouched.
timespec ProcessTime()
{
  const uint64_t us = sceKernelGetProcessTime();
  return {static_cast<time_t>(us / 1000000), static_cast<long>(us % 1000000 * 1000)};
}
} // namespace

extern "C" int __wrap_clock_gettime(clockid_t id, timespec* value)
{
  if (!value)
  {
    errno = EINVAL;
    return -1;
  }
  if (!IsMonotonic(id))
    return __real_clock_gettime(id, value);
  *value = ProcessTime();
  return 0;
}

extern "C" int __wrap_clock_nanosleep(clockid_t id, int flags, const timespec* req, timespec* rem)
{
  if (!IsMonotonic(id) || flags != TIMER_ABSTIME)
    return __real_clock_nanosleep(id, flags, req, rem);
  if (!req || req->tv_nsec < 0 || req->tv_nsec >= 1000000000L)
    return EINVAL;

  // Orbis libc forwards the absolute time to a relative sleep. In particular
  // CPython's time.sleep() would block for uptime plus the requested delay.
  const timespec now = ProcessTime();
  if (req->tv_sec < now.tv_sec ||
      (req->tv_sec == now.tv_sec && req->tv_nsec <= now.tv_nsec))
    return 0;
  timespec delta{req->tv_sec - now.tv_sec, req->tv_nsec - now.tv_nsec};
  if (delta.tv_nsec < 0)
  {
    --delta.tv_sec;
    delta.tv_nsec += 1000000000L;
  }
  // An absolute sleep does not update rem. The caller retries the same
  // deadline on EINTR, recalculating the remaining interval each time.
  return nanosleep(&delta, nullptr) == 0 ? 0 : errno;
}
