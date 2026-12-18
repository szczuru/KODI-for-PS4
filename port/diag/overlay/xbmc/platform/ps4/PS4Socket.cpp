// SPDX-License-Identifier: GPL-2.0-or-later
// Adapted from washaka81/KODI-for-PS4 v0.1.6-alpha-1, PlatformFreebsd.cpp.
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <cerrno>
#include "PS4RuntimePolicy.h"

extern "C" int __real_socket(int, int, int);
extern "C" int __wrap_socket(int domain, int type, int protocol)
{
  const int fd = __real_socket(domain, type, protocol);
  if (fd < 0)
  {
    const int error = errno;
    if (error == EMFILE)
      PS4Runtime::socketFailures.fetch_add(1, std::memory_order_relaxed);
    errno = error;
    return fd;
  }
  int peak = PS4Runtime::peakSocket.load(std::memory_order_relaxed);
  while (fd > peak && !PS4Runtime::peakSocket.compare_exchange_weak(
                          peak, fd, std::memory_order_relaxed))
  {
  }
  return fd;
}

/* OpenOrbis' <sys/socket.h> uses Linux's MSG_* values while the PS4 kernel
 * is FreeBSD 9.  Static libraries already built against those headers (curl,
 * FFmpeg, ...) pass the Linux bits straight to the kernel: MSG_NOSIGNAL
 * (0x4000) becomes MSG_NBIO, MSG_DONTWAIT (0x40) becomes MSG_WAITALL, and so
 * on.  Translate at the link boundary so the runtime remains agnostic to the
 * caller.  The header is left untouched; code that includes a corrected
 * header would not be translated twice because this runtime-owned build does
 * not install one. */
static_assert(MSG_DONTWAIT == 0x40 && MSG_WAITALL == 0x100 && MSG_NOSIGNAL == 0x4000,
              "Recheck socket translation when updating OpenOrbis");

namespace
{
constexpr int kLinuxMsgEor = 0x0080;
constexpr int kLinuxMsgTrunc = 0x0020;
constexpr int kLinuxMsgCtrunc = 0x0008;
constexpr int kLinuxMsgWaitAll = 0x0100;
constexpr int kLinuxMsgDontWait = 0x0040;
constexpr int kLinuxMsgNoSignal = 0x4000;
constexpr int kLinuxMsgMore = 0x8000; /* unsupported by FreeBSD 9 */
constexpr int kLinuxMsgCmsgCloexec = 0x40000000; /* unsupported by FreeBSD 9 */

constexpr int kBsdMsgEor = 0x0008;
constexpr int kBsdMsgTrunc = 0x0010;
constexpr int kBsdMsgCtrunc = 0x0020;
constexpr int kBsdMsgWaitAll = 0x0040;
constexpr int kBsdMsgDontWait = 0x0080;
constexpr int kBsdMsgNoSignal = 0x20000;

int ToBsdMsgFlags(int flags)
{
  /* Several Linux and BSD bits share numeric values (Linux MSG_DONTWAIT is
   * BSD MSG_WAITALL, Linux MSG_EOR is BSD MSG_DONTWAIT, ...), so clearing
   * each source bit while setting its target corrupts combinations: with
   * WAITALL|DONTWAIT the DONTWAIT move cleared the WAITALL bit just set.
   * Clear every translated Linux bit first, then set the BSD bits from the
   * original flags. */
  constexpr int kLinuxTranslated = kLinuxMsgEor | kLinuxMsgTrunc | kLinuxMsgCtrunc |
                                   kLinuxMsgWaitAll | kLinuxMsgDontWait | kLinuxMsgNoSignal;
  int out = flags & ~(kLinuxTranslated | kLinuxMsgMore | kLinuxMsgCmsgCloexec);
  if (flags & kLinuxMsgEor)
    out |= kBsdMsgEor;
  if (flags & kLinuxMsgTrunc)
    out |= kBsdMsgTrunc;
  if (flags & kLinuxMsgCtrunc)
    out |= kBsdMsgCtrunc;
  if (flags & kLinuxMsgWaitAll)
    out |= kBsdMsgWaitAll;
  if (flags & kLinuxMsgDontWait)
    out |= kBsdMsgDontWait;
  if (flags & kLinuxMsgNoSignal)
    out |= kBsdMsgNoSignal;
  return out;
}

int ToLinuxMsgFlags(int flags)
{
  /* Same collision as ToBsdMsgFlags in the return direction (kernel
   * msg_flags): clear every translated BSD bit first, then set Linux bits. */
  constexpr int kBsdTranslated = kBsdMsgEor | kBsdMsgTrunc | kBsdMsgCtrunc |
                                 kBsdMsgWaitAll | kBsdMsgDontWait | kBsdMsgNoSignal;
  int out = flags & ~kBsdTranslated;
  if (flags & kBsdMsgEor)
    out |= kLinuxMsgEor;
  if (flags & kBsdMsgTrunc)
    out |= kLinuxMsgTrunc;
  if (flags & kBsdMsgCtrunc)
    out |= kLinuxMsgCtrunc;
  if (flags & kBsdMsgWaitAll)
    out |= kLinuxMsgWaitAll;
  if (flags & kBsdMsgDontWait)
    out |= kLinuxMsgDontWait;
  if (flags & kBsdMsgNoSignal)
    out |= kLinuxMsgNoSignal;
  return out;
}
} // namespace

extern "C" ssize_t __real_send(int fd, const void* buf, size_t len, int flags);
extern "C" ssize_t __real_recv(int fd, void* buf, size_t len, int flags);
extern "C" ssize_t __real_sendto(int fd,
                                 const void* buf,
                                 size_t len,
                                 int flags,
                                 const struct sockaddr* addr,
                                 socklen_t addrlen);
extern "C" ssize_t __real_recvfrom(int fd,
                                   void* buf,
                                   size_t len,
                                   int flags,
                                   struct sockaddr* addr,
                                   socklen_t* addrlen);
extern "C" ssize_t __real_sendmsg(int fd, const struct msghdr* msg, int flags);
extern "C" ssize_t __real_recvmsg(int fd, struct msghdr* msg, int flags);

extern "C" ssize_t __wrap_send(int fd, const void* buf, size_t len, int flags)
{
  return __real_send(fd, buf, len, ToBsdMsgFlags(flags));
}

extern "C" ssize_t __wrap_recv(int fd, void* buf, size_t len, int flags)
{
  return __real_recv(fd, buf, len, ToBsdMsgFlags(flags));
}

extern "C" ssize_t __wrap_sendto(int fd,
                                 const void* buf,
                                 size_t len,
                                 int flags,
                                 const struct sockaddr* addr,
                                 socklen_t addrlen)
{
  return __real_sendto(fd, buf, len, ToBsdMsgFlags(flags), addr, addrlen);
}

extern "C" ssize_t __wrap_recvfrom(int fd,
                                   void* buf,
                                   size_t len,
                                   int flags,
                                   struct sockaddr* addr,
                                   socklen_t* addrlen)
{
  return __real_recvfrom(fd, buf, len, ToBsdMsgFlags(flags), addr, addrlen);
}

extern "C" ssize_t __wrap_sendmsg(int fd, const struct msghdr* msg, int flags)
{
  return __real_sendmsg(fd, msg, ToBsdMsgFlags(flags));
}

extern "C" ssize_t __wrap_recvmsg(int fd, struct msghdr* msg, int flags)
{
  const ssize_t result = __real_recvmsg(fd, msg, ToBsdMsgFlags(flags));
  if (result >= 0 && msg)
    msg->msg_flags = ToLinuxMsgFlags(msg->msg_flags);
  return result;
}

// The SDK uses Linux TCP numbers even though SOL_SOCKET is BSD. In
// FreeBSD 9 option 4 is TCP_NOPUSH, not TCP_KEEPIDLE. Passing 30 there
// holds short writes including ClientHello and local HTTP requests.
// Reject unsupported Linux tuning at the final link boundary, including
// calls made inside prebuilt FFmpeg, OpenSSL and libcurl archives.
static_assert(TCP_KEEPIDLE == 4 && TCP_NODELAY == 1, "Recheck the SDK TCP ABI");
extern "C" int __real_setsockopt(int, int, int, const void*, socklen_t);

extern "C" int __wrap_setsockopt(int fd, int level, int name, const void* value, socklen_t len)
{
  if (level == IPPROTO_TCP)
  {
    switch (name)
    {
      case TCP_KEEPIDLE:
      case TCP_KEEPINTVL:
      case TCP_KEEPCNT:
      case TCP_QUICKACK:
      case TCP_THIN_LINEAR_TIMEOUTS:
      case TCP_THIN_DUPACK:
      case TCP_USER_TIMEOUT:
        errno = ENOPROTOOPT;
        return -1;
    }
  }
  return __real_setsockopt(fd, level, name, value, len);
}
