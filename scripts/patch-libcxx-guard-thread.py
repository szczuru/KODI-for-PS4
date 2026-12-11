#!/usr/bin/env python3
"""Fix OpenOrbis libc++abi's process ID masquerading as a static-guard thread ID.

Only change cxa_guard's one syscall relocation, after verifying the helper and
the call site. pthread_self returns a per-thread handle on Orbis; its low 32 bits
are used by libc++abi's existing guard owner field. The obsolete syscall argument
is harmless for the x86-64 ABI's zero-argument pthread_self call.
"""
import argparse
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile


def inspect(data):
    assert data[:6] == b"\x7fELF\x02\x01", "Expected ELF64"
    start = struct.unpack_from("<Q", data, 40)[0]
    size, count = struct.unpack_from("<HH", data, 58)
    sections = [struct.unpack_from("<IIQQQQIIQQ", data, start + i * size)
                for i in range(count)]
    tables = {}
    helpers = []
    for index, sec in enumerate(sections):
        if sec[1] != 2:
            continue
        strings = sections[sec[6]]
        text = data[strings[4]:strings[4] + strings[5]]
        symbols = []
        for offset in range(sec[4], sec[4] + sec[5], sec[9]):
            name, info, other, sh, address, length = struct.unpack_from("<IBBHQQ", data, offset)
            name = text[name:text.index(0, name)].decode()
            symbols.append(name)
            if name.endswith("16PlatformThreadIDEv") and length:
                code = sections[sh]
                pos = code[4] + address - code[3]
                assert data[pos:pos + length].count(bytes.fromhex("bf14000000")) == 1
                helpers.append((sh, address, length))
        tables[index] = symbols
    assert len(helpers) == 1, "Expected one PlatformThreadID helper"
    calls = []
    for sec in sections:
        if sec[1] != 4:
            continue
        for offset in range(sec[4], sec[4] + sec[5], sec[9]):
            address, info, addend = struct.unpack_from("<QQq", data, offset)
            name = tables[sec[6]][info >> 32]
            if name not in ("syscall", "pthread_self"):
                continue
            sh, begin, length = helpers[0]
            assert sec[7] == sh and begin <= address < begin + length, \
                "Unexpected syscall/thread-self outside PlatformThreadID"
            assert info & 0xFFFFFFFF in (2, 4), "Expected x86-64 call relocation"
            calls.append(name)
    assert calls in (["syscall"], ["pthread_self"]), calls
    return calls[0]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--toolchain", required=True)
    args = parser.parse_args()
    root = Path(args.toolchain).resolve() / "lib"
    patched = 0
    for archive in (root / "libc++abi.a", root / "libc++.a"):
        if not archive.exists():
            continue
        members = subprocess.check_output(["ar", "t", str(archive)], text=True).splitlines()
        members = [name for name in members if "cxa_guard" in name and name.endswith(".o")]
        for member in members:
            with tempfile.TemporaryDirectory() as temp:
                subprocess.run(["ar", "x", str(archive), member], cwd=temp, check=True)
                obj = Path(temp) / member
                if inspect(obj.read_bytes()) == "syscall":
                    backup = archive.with_name(archive.name + ".before-guard-thread")
                    if not backup.exists():
                        shutil.copy2(archive, backup)
                    subprocess.run(["llvm-objcopy", "--redefine-sym", "syscall=pthread_self",
                                    str(obj)], check=True)
                    assert inspect(obj.read_bytes()) == "pthread_self"
                    subprocess.run(["ar", "r", str(archive), member], cwd=temp, check=True)
                patched += 1
    assert patched, "No cxa_guard object found"
    print(f"libc++abi: verified {patched} static-guard object(s) use pthread_self")


if __name__ == "__main__":
    main()
