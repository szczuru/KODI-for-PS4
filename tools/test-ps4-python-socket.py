"""Check Python socket defaults without connecting to any external service."""
from pathlib import Path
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
finally:
    socket.socket = original
