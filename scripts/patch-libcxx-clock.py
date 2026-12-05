#!/usr/bin/env python3
"""Correct the Linux clock ID embedded in OpenOrbis's prebuilt libc++.

steady_clock::now calls the imported kernel clock_gettime with 1. Orbis uses
4 for the monotonic wall clock (the SDK C headers name it MONOTONIC_RAW).
Restrict the change to this symbol; do not rewrite unrelated constants.
"""
import argparse
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile


def patch(data):
    assert data[:6] == b"\x7fELF\x02\x01", "Expected ELF64 little endian"
    shoff = struct.unpack_from("<Q", data, 40)[0]
    entsize, count = struct.unpack_from("<HH", data, 58)
    sections = [struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * entsize)
                for i in range(count)]
    matches = []
    for section in sections:
        if section[1] != 2:
            continue
        strings_section = sections[section[6]]
        strings = data[strings_section[4]:strings_section[4] + strings_section[5]]
        for pos in range(section[4], section[4] + section[5], section[9]):
            name, _, _, index, value, size = struct.unpack_from("<IBBHQQ", data, pos)
            symbol = strings[name:strings.index(0, name)]
            if symbol == b"_ZNSt3__16chrono12steady_clock3nowEv" and size:
                target = sections[index]
                matches.append((target[4] + value - target[3], size))
    assert len(matches) == 1, "Expected one defined steady_clock::now"
    start, size = matches[0]
    code = data[start:start + size]
    old, new = bytes.fromhex("bf01000000"), bytes.fromhex("bf04000000")
    if code.count(old) == 0 and code.count(new) == 1:
        return data
    assert code.count(old) == 1 and code.count(new) == 0, "Unknown clock code; refusing patch"
    offset = start + code.index(old)
    return data[:offset] + new + data[offset + len(old):]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--toolchain", required=True)
    args = parser.parse_args()
    library = Path(args.toolchain).resolve() / "lib/libc++.a"
    with tempfile.TemporaryDirectory() as directory:
        subprocess.run(["ar", "x", str(library), "chrono.cpp.o"], cwd=directory, check=True)
        obj = Path(directory) / "chrono.cpp.o"
        original = obj.read_bytes()
        result = patch(original)
        if result != original:
            backup = library.with_name(library.name + ".before-monotonic")
            if not backup.exists():
                shutil.copy2(library, backup)
            obj.write_bytes(result)
            subprocess.run(["ar", "r", str(library), obj.name], cwd=directory, check=True)
    print("libc++ steady_clock: Orbis monotonic clock ID 4 verified")


if __name__ == "__main__":
    main()
