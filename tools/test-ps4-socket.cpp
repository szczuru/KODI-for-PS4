// SPDX-License-Identifier: GPL-2.0-or-later
#include "PS4Socket.cpp"
#include "PS4RuntimePolicy.h"

#include <cassert>
#include <cerrno>

extern "C" ssize_t __real_send(int, const void*, size_t, int flags)
{
  assert(flags == 0x20000);
  errno = EPIPE;
  return -1;
}
extern "C" ssize_t __real_recv(int, void*, size_t, int flags)
{
  assert(flags == 0x82);
  return 1;
}
extern "C" ssize_t __real_sendto(int, const void*, size_t, int flags, const sockaddr*, socklen_t)
{
  return flags;
}
extern "C" ssize_t __real_recvfrom(int, void*, size_t, int flags, sockaddr*, socklen_t*)
{
  return flags;
}
extern "C" ssize_t __real_sendmsg(int, const msghdr*, int flags)
{
  return flags;
}
extern "C" ssize_t __real_recvmsg(int fd, msghdr* msg, int flags)
{
  assert(flags == 0x80);
  if (fd < 0)
    return -1;
  msg->msg_flags = 0x10 | 0x20;
  return 3;
}

static int forwarded;
extern "C" int __real_setsockopt(int fd, int level, int name, const void* value, socklen_t len)
{
  assert(fd == 7 && len == sizeof(int) && *static_cast<const int*>(value) == 1);
  assert((level == IPPROTO_TCP && name == TCP_NODELAY) || level == SOL_SOCKET);
  ++forwarded;
  return 0;
}

extern "C" int __real_socket(int domain, int type, int protocol)
{
  assert(domain == AF_INET && type == SOCK_STREAM);
  if (protocol < 0)
    errno = -protocol;
  return protocol < 0 ? -1 : protocol;
}

int main()
{
  using namespace PS4Runtime;
  static_assert(DescriptorTarget(128, 512, 1024) == 512);
  static_assert(DescriptorTarget(128, UINT64_MAX, 1024) == 1024);
  static_assert(DescriptorTarget(4096, 4096, 1024) == 4096);
  assert(__wrap_socket(AF_INET, SOCK_STREAM, 210) == 210);
  assert(__wrap_socket(AF_INET, SOCK_STREAM, 5) == 5);
  assert(peakSocket.exchange(-1) == 210);
  assert(__wrap_socket(AF_INET, SOCK_STREAM, -EBADF) == -1 && errno == EBADF);
  assert(socketFailures.load() == 0);
  assert(__wrap_socket(AF_INET, SOCK_STREAM, -EMFILE) == -1 && errno == EMFILE);
  assert(socketFailures.exchange(0) == 1);
  static_assert(CanInstall(2 * MiB, 37 * MiB, InstallDirect(4030 * MiB, 4352 * MiB, 256 * MiB)));
  static_assert(CanInstall(40 * MiB, 37 * MiB, 1024 * MiB));
  static_assert(!CanInstall(40 * MiB, 37 * MiB, 0));
  static_assert(!CanInstall(0, 4 * MiB, 4096 * MiB));
  static_assert(!CanInstall(UINT64_MAX, 40 * MiB, 4030 * MiB));
  static_assert(InstallDirect(4096 * MiB, 256 * MiB, 256 * MiB) == 0);
  static_assert(InstallDirect(255 * MiB, 4096 * MiB, 0) == 0);
  static_assert(InstallDirect(512 * MiB, 4096 * MiB, 0) == 256 * MiB);
  const int one = 1;
  const int unsupported[] = {4, 5, 6, 12, 16, 17, 18};
  for (int name : unsupported)
  {
    assert(__wrap_setsockopt(7, IPPROTO_TCP, name, &one, sizeof(one)) == -1);
    assert(errno == ENOPROTOOPT);
  }
  assert(__wrap_setsockopt(7, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one)) == 0);
  assert(__wrap_setsockopt(7, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one)) == 0);
  assert(__wrap_setsockopt(7, SOL_SOCKET, 4, &one, sizeof(one)) == 0);
  assert(forwarded == 3);

  // Exercise all combinations, including collisions such as WAITALL and DONTWAIT.
  constexpr int sdk[] = {MSG_EOR, MSG_TRUNC, MSG_CTRUNC, MSG_WAITALL, MSG_DONTWAIT, MSG_NOSIGNAL};
  constexpr int bsd[] = {8, 16, 32, 64, 128, 0x20000};
  for (int mask = 0; mask < 64; ++mask)
  {
    int from = MSG_PEEK;
    int to = MSG_PEEK;
    for (int i = 0; i < 6; ++i)
    {
      if (!(mask & (1 << i)))
        continue;
      from |= sdk[i];
      to |= bsd[i];
    }
    assert(ToBsdMsgFlags(from | MSG_MORE | MSG_CMSG_CLOEXEC) == to);
    assert(ToLinuxMsgFlags(to) == from);
  }
  assert(__wrap_send(1, nullptr, 0, MSG_NOSIGNAL) == -1 && errno == EPIPE);
  assert(__wrap_recv(1, nullptr, 0, MSG_DONTWAIT | MSG_PEEK) == 1);
  assert(__wrap_sendto(1, nullptr, 0, MSG_DONTWAIT, nullptr, 0) == 128);
  assert(__wrap_recvfrom(1, nullptr, 0, MSG_WAITALL, nullptr, nullptr) == 64);
  assert(__wrap_sendmsg(1, nullptr, MSG_NOSIGNAL) == 0x20000);
  msghdr msg{};
  assert(__wrap_recvmsg(1, &msg, MSG_DONTWAIT) == 3);
  assert(msg.msg_flags == (MSG_TRUNC | MSG_CTRUNC));
  msg.msg_flags = 0x10;
  assert(__wrap_recvmsg(-1, &msg, MSG_DONTWAIT) == -1 && msg.msg_flags == 0x10);
}
