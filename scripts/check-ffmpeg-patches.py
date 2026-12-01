#!/usr/bin/env python3
"""Check the default FFmpeg patch series against Kodi's pinned source archive."""

import argparse
import hashlib
from pathlib import Path
import re
import subprocess
import tarfile
import tempfile
import urllib.request


def validate_hunk_lengths(filename, patch):
    # GNU patch and git apply can silently ignore surplus added lines after a
    # hunk. That previously dropped the closing #endif of videodec2dec.h.
    expected = None
    actual = [0, 0]
    start = 0
    lines = patch.decode().splitlines() + [""]
    for index, line in enumerate(lines):
        header = re.match(r"@@ -\d+(?:,(\d+))? \+\d+(?:,(\d+))? @@", line)
        file_header = (line.startswith("--- ") and index + 1 < len(lines)
                       and lines[index + 1].startswith("+++ "))
        boundary = (header or file_header or line == "-- " or not line
                    or line[0] not in " +-\\")
        if boundary:
            if expected is not None and actual != expected:
                raise SystemExit(
                    f"{filename}:{start}: hunk declares {expected} old/new lines, "
                    f"but contains {actual}"
                )
            expected = None
        if header:
            expected = [int(value) if value is not None else 1
                        for value in header.groups()]
            actual = [0, 0]
            start = index + 1
        elif expected is not None:
            actual[0] += line.startswith((" ", "-"))
            actual[1] += line.startswith((" ", "+"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kodi-dir", type=Path, required=True)
    parser.add_argument("--archive", type=Path)
    parser.add_argument("--patch", default="patch")
    args = parser.parse_args()
    depends = args.kodi_dir / "tools/depends/target/ffmpeg"
    version = dict(re.findall(r"^(\w+)=(.*)$", (depends / "FFMPEG-VERSION").read_text(), re.M))
    name = f"{version['LIBNAME']}-{version['VERSION']}"
    build = Path(__file__).resolve().parent.parent / "build"
    build.mkdir(exist_ok=True)
    archive = args.archive or build / f"{name}.tar.xz"
    if not archive.exists():
        with urllib.request.urlopen(
            f"https://mirrors.kodi.tv/build-deps/sources/{name}.tar.xz", timeout=60
        ) as response:
            archive.write_bytes(response.read())
    if hashlib.sha512(archive.read_bytes()).hexdigest() != version["SHA512"]:
        raise SystemExit(f"FFmpeg source checksum mismatch: {archive}")

    # Both branches of DISABLE_FFMPEG_SOURCE_PLUGINS mention patch 002.
    names = dict.fromkeys(re.findall(
        r"<SOURCE_DIR>/([^\s\";]+\.patch)", (depends / "CMakeLists.txt").read_text()
    ))
    if not names:
        raise SystemExit("No FFmpeg patches found in CMakeLists.txt")
    patches = [(name, (depends / name).read_bytes()) for name in names]
    paths = set()
    for filename, patch in patches:
        validate_hunk_lengths(filename, patch)
        paths.update(f"{name}/{path}" for path in re.findall(
            r"^(?:--- a/|\+\+\+ b/)([^\r\n\t ]+)", patch.decode(), re.M
        ))

    # Only files touched by the patches are needed; avoid unpacking the test media.
    with tempfile.TemporaryDirectory(prefix="ffmpeg-patches-", dir=build) as temporary:
        with tarfile.open(archive) as source:
            source.extractall(temporary, members=[m for m in source if m.name in paths],
                              filter="data")
        for filename, patch in patches:
            result = subprocess.run(
                [args.patch, "--batch", "--forward", "--fuzz=0", "-p1"],
                cwd=Path(temporary) / name, input=patch, capture_output=True
            )
            if result.returncode:
                print((result.stdout + result.stderr).decode(errors="replace"))
                raise SystemExit(f"FFmpeg patch failed: {filename}")
            print(f"FFmpeg patch OK: {filename}", flush=True)


if __name__ == "__main__":
    main()
