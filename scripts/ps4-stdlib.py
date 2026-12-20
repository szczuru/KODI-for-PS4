# SPDX-License-Identifier: GPL-2.0-or-later
"""Adapt the staged CPython 3.14 library to the console's process model."""
import errno
from pathlib import Path
import runpy
import sys


def main():
    path = Path(sys.argv[1])
    source = path.read_text(encoding="utf-8")
    assignments = [line for line in source.splitlines() if line.startswith("_can_fork_exec = ")]
    if len(assignments) != 1 or "if not _can_fork_exec:" not in source:
        raise SystemExit("Review CPython subprocess port for this version")
    path.write_text(source.replace(assignments[0], "_can_fork_exec = False"), encoding="utf-8")
    # Test the actual staged file on the build host.
    module = runpy.run_path(str(path))
    if "_fork_exec" in module or module["_can_fork_exec"]:
        raise SystemExit("Unexpected fork support in PS4 stdlib")
    try:
        module["Popen"](["ps4-no-process-test"])
    except OSError as exc:
        if exc.errno != errno.ENOTSUP:
            raise
    else:
        raise SystemExit("Popen should be unavailable on PS4")


if __name__ == "__main__":
    main()
