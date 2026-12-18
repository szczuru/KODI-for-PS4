// SPDX-License-Identifier: GPL-2.0-or-later
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <time.h>

extern "C" int __wrap_clock_gettime(clockid_t, timespec*);
extern "C" int __wrap_clock_nanosleep(clockid_t, int, const timespec*, timespec*);

static uint64_t uptime;
static int sleeps;
static bool interrupt;
static timespec delay;

extern "C" uint64_t sceKernelGetProcessTime()
{
  return uptime;
}
extern "C" int __real_clock_gettime(clockid_t id, timespec* value)
{
  assert(id == CLOCK_REALTIME);
  *value = {12345, 99};
  return 0;
}
extern "C" int __real_clock_nanosleep(clockid_t id, int flags, const timespec*, timespec*)
{
  assert(id == CLOCK_REALTIME || flags == 0);
  return 42;
}
extern "C" int __wrap_nanosleep(const timespec* req, timespec* rem)
{
  assert(!rem);
  delay = *req;
  ++sleeps;
  errno = EINTR;
  return interrupt ? -1 : 0;
}

int main()
{
  timespec now{};
  assert(__wrap_clock_gettime(CLOCK_REALTIME, &now) == 0 && now.tv_sec == 12345);
  assert(__wrap_clock_gettime(CLOCK_MONOTONIC, nullptr) == -1 && errno == EINVAL);
  assert(__wrap_clock_nanosleep(CLOCK_REALTIME, TIMER_ABSTIME, &now, nullptr) == 42);
  assert(__wrap_clock_nanosleep(CLOCK_MONOTONIC, 0, &now, nullptr) == 42);
  const clockid_t ids[] = {CLOCK_MONOTONIC, CLOCK_MONOTONIC_RAW, CLOCK_MONOTONIC_COARSE};
  for (const auto id : ids)
  {
    sleeps = 0;
    uptime = 3600990000ULL;
    assert(__wrap_clock_gettime(id, &now) == 0);
    assert(now.tv_sec == 3600 && now.tv_nsec == 990000000);
    const timespec bad{3601, 1000000000};
    assert(__wrap_clock_nanosleep(id, TIMER_ABSTIME, &bad, nullptr) == EINVAL);
    assert(__wrap_clock_nanosleep(id, TIMER_ABSTIME, nullptr, nullptr) == EINVAL);
    assert(__wrap_clock_nanosleep(id, TIMER_ABSTIME, &now, nullptr) == 0);
    assert(!sleeps);
    const timespec deadline{3601, 15000000};
    timespec rem{77, 88};
    interrupt = true;
    assert(__wrap_clock_nanosleep(id, TIMER_ABSTIME, &deadline, &rem) == EINTR);
    assert(sleeps == 1 && delay.tv_sec == 0 && delay.tv_nsec == 25000000);
    assert(rem.tv_sec == 77 && rem.tv_nsec == 88);
    uptime += 12000;
    interrupt = false;
    assert(__wrap_clock_nanosleep(id, TIMER_ABSTIME, &deadline, nullptr) == 0);
    assert(sleeps == 2 && delay.tv_sec == 0 && delay.tv_nsec == 13000000);
    uptime += 1000000;
    assert(__wrap_clock_nanosleep(id, TIMER_ABSTIME, &deadline, nullptr) == 0);
    assert(sleeps == 2);
  }
}
