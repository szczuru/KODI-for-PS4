"""PS4 network defaults for Kodi's embedded Python.

Kodi's curl sockets are tuned in PS4OpenSocket, but Python add-ons use their
own sockets (requests/urllib3/http.client).  This sitecustomize applies the
same generic options so small HTTPS requests do not pay Nagle/delayed-ACK
latency and streams keep the same kernel buffers.

No host, IP, SSID or MTU is hardcoded.  TCP_MAXSEG is intentionally not set:
the Orbis kernel rejects it with EINVAL; let the kernel negotiate, and note
that a pre-connect getsockopt() can report 536 even when the path MTU is
larger.
"""

import errno
import gc
import socket
import time

_original_socket = socket.socket

# Fan-out across many providers makes large per-socket buffers expensive.
# Preserve the user's explicit override for high-throughput connections.
_BUFFER_KB = 64
try:
    with open("/data/kodi/net-buffer-kb", encoding="ascii") as _f:
        _BUFFER_KB = int(_f.read().strip())
except (OSError, ValueError):
    pass
_BUFFER_KB = max(64, min(2048, _BUFFER_KB))
_RCVBUF = _BUFFER_KB * 1024
_SNDBUF = _BUFFER_KB * 1024


def _tune(sock):
    try:
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    except (AttributeError, OSError):
        pass
    try:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, _RCVBUF)
    except OSError:
        pass
    try:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, _SNDBUF)
    except OSError:
        pass
    try:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_KEEPALIVE, 1)
    except OSError:
        pass
    # Do not set Linux TCP_KEEPIDLE (4). On Orbis it can enable TCP_NOPUSH.


_next_collection = 0.0


class _PS4TunedSocket(_original_socket):
    def __init__(self, *args, **kwargs):
        global _next_collection
        try:
            super().__init__(*args, **kwargs)
        except OSError as exc:
            # Reused Python interpreters can retain unreachable response
            # cycles. Retry creation once, never touch a supplied descriptor
            # or replay a request. Throttle collection across provider threads.
            if (exc.errno != errno.EMFILE or len(args) > 3
                    or kwargs.get("fileno") is not None):
                raise
            now = time.monotonic()
            if now < _next_collection:
                raise
            _next_collection = now + 5.0
            gc.collect()
            super().__init__(*args, **kwargs)
        if self.family in (socket.AF_INET, socket.AF_INET6) and self.type == socket.SOCK_STREAM:
            _tune(self)


socket.socket = _PS4TunedSocket
