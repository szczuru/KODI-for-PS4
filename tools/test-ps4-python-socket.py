"""Check Python socket defaults without connecting to any external service."""
from pathlib import Path
import errno
import runpy
import socket
from unittest.mock import patch

root = Path(__file__).resolve().parents[1]
original = socket.socket
calls = []


def record(sock, level, option, value):
    calls.append((level, option, value))


try:
    with patch.object(original, "setsockopt", record):
        runpy.run_path(str(root / "port/python/sitecustomize.py"))
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM):
            pass
        assert (socket.IPPROTO_TCP, socket.TCP_NODELAY, 1) in calls
        assert (socket.SOL_SOCKET, socket.SO_KEEPALIVE, 1) in calls
        assert all(level != socket.IPPROTO_TCP or name == socket.TCP_NODELAY
                   for level, name, _ in calls)
        calls.clear()
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM):
            pass
        assert not calls

        real_init = original.__init__
        attempts = []

        def limited(sock, *args, **kwargs):
            attempts.append(1)
            if len(attempts) == 1:
                raise OSError(errno.EMFILE, "descriptor limit")
            real_init(sock, *args, **kwargs)

        with patch.object(original, "__init__", limited), patch("gc.collect") as collect:
            with socket.socket(socket.AF_INET, socket.SOCK_STREAM):
                pass
            assert len(attempts) == 2
            collect.assert_called_once_with()
            attempts.clear()
            try:
                socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            except OSError as exc:
                assert exc.errno == errno.EMFILE
            else:
                raise AssertionError("second failure was swallowed")
            assert len(attempts) == 1
            collect.assert_called_once_with()
finally:
    socket.socket = original
