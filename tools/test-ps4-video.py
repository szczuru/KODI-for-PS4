# SPDX-License-Identifier: GPL-2.0-or-later
"""Run the actual PS4 FFmpeg surface helpers with ASan and UBSan."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
patch = root / "port/diag/overlay/tools/depends/target/ffmpeg/017-ffmpeg-all-ps4-videodec2.patch"
source = patch.read_text(encoding="utf-8").split("+/* BEGIN PS4 surface helpers */\n")[1]
source = source.split("+/* END PS4 surface helpers */")[0]
assert all(line.startswith("+") for line in source.splitlines())
helpers = "\n".join(line[1:] for line in source.splitlines())
tests = r"""
#include <assert.h>
#include <string.h>

int main(void)
{
    const size_t uhd = 3840 * 2160 * 3;
    assert(vd2_valid_surface(1280, 720, 1280, 8, 1382400, 1382400));
    assert(vd2_valid_surface(1920, 1088, 1920, 8, 4 << 20, 0));
    assert(vd2_valid_surface(3840, 2160, 3840, 8, uhd / 2, uhd / 2));
    assert(vd2_valid_surface(3840, 2160, 7680, 10, uhd, uhd));
    assert(vd2_valid_surface(4096, 2160, 8192, 10, 32 << 20, 0));
    assert(!vd2_valid_surface(7680, 4320, 7680, 8, SIZE_MAX, 0));
    assert(!vd2_valid_surface(3840, 2160, 3840, 10, uhd, 0));
    assert(!vd2_valid_surface(3840, 2160, 7680, 10, uhd - 1, 0));
    assert(!vd2_valid_surface(3840, 2160, 7680, 10, uhd, uhd - 1));
    assert(!vd2_valid_surface(3840, 2160, 7680, 10, uhd, uhd + 1));
    assert(!vd2_valid_surface(1919, 1080, 1920, 8, 4 << 20, 0));
    assert(!vd2_valid_surface(1920, 1080, -1, 8, SIZE_MAX, 0));

    /* Padded, unaligned rows with a SIMD tail. Include black, neutral
       chroma and white, and check that destination padding stays intact. */
    const uint16_t values[] = {0, 1, 63, 64, 512, 940, 1023};
    uint8_t src[3 * 96 + 1], dst[3 * 48 + 1];
    memset(src, 0, sizeof(src));
    memset(dst, 0xaa, sizeof(dst));
    for (int y = 0; y < 3; y++)
        for (int x = 0; x < 38; x++) {
            uint16_t v = values[(x + y) % 7];
            src[1 + y * 96 + x * 2] = v & 255;
            src[2 + y * 96 + x * 2] = v >> 8;
        }
    vd2_copy10(dst + 1, 48, src + 1, 96, 38, 3);
    assert(dst[0] == 0xaa);
    for (int y = 0; y < 3; y++)
        for (int x = 0; x < 48; x++)
            assert(dst[1 + y * 48 + x] == (x < 38 ? values[(x + y) % 7] / 4 : 0xaa));
    return 0;
}
"""

with tempfile.TemporaryDirectory() as work:
    binary = Path(work) / "test-video"
    for extra in ([], ["-U__SSE2__"]):
        subprocess.run(["cc", "-x", "c", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-no-pie", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                        *extra, "-o", str(binary), "-"], input=helpers + tests, text=True, check=True)
        subprocess.run([str(binary)], check=True)

