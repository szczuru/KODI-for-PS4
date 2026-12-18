// SPDX-License-Identifier: GPL-2.0-or-later
#include "PS4Socket.cpp"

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

int main()
{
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
