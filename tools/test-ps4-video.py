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
    const uint64_t mib = 1u << 20;
    assert(vd2_memory_fits(8*mib, 300*mib, 64*mib, 36*mib, 65536, 11));
    assert(!vd2_memory_fits(UINT64_MAX, 0, 0, uhd, 0, 11));
    assert(!vd2_memory_fits(0, 0, 0, 0, 0, 11));
    assert(!vd2_memory_fits(0, 0, 0, uhd, 0, 33));
    assert(!vd2_memory_fits(0, 0, 0, uhd, 32767, 11));
    assert(!vd2_memory_fits(0, 0, 0, 65*mib, 0, 11));
    assert(!vd2_memory_fits(512*mib, 512*mib, 0, uhd, 0, 11));
    assert(vd2_memory_fits(512*mib, 512*mib, 0, uhd, 0, 9));
    assert(!vd2_memory_fits(512*mib, 512*mib, 0, uhd, 16*mib, 9));
    uint8_t src10[8 * 96 + 1], out10[4 * 32 + 1];
    for (int n = 0; n < 8 * 48; ++n) {
        unsigned sample = (n * 237 + 17) & 1023;
        src10[1 + 2*n] = sample & 255;
        src10[2 + 2*n] = sample >> 8;
    }
    for (int uv = 0; uv <= 1; ++uv) {
        const int step = uv + 1;
        memset(out10, 0xcc, sizeof(out10));
        vd2_half10(out10 + 1, 32, src10 + 1, 96, 44, 8, uv);
        assert(out10[0] == 0xcc);
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 32; ++x) {
                int expected = 0xcc;
                if (x < 22) {
                    int n = 96*y + 2*x - x%step;
                    int l = ((n*237+17)&1023) + (((n+48)*237+17)&1023);
                    int r = (((n+step)*237+17)&1023) + (((n+step+48)*237+17)&1023);
                    expected = ((l+1)/2 + (r+1)/2 + 1) / 8;
                }
                assert(out10[1 + 32*y + x] == expected);
            }
    }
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
    // Check luma and interleaved chroma against an independent 2x2
    // reference, including unaligned input, row padding and the SIMD tail.
    _Alignas(64) uint8_t input[8 * 3904];
    uint8_t output[4 * 1936 + 1];
    for (size_t n = 0; n < sizeof(input); ++n)
        input[n] = (uint8_t)(n * 97 + n / 47);
    for (int uv = 0; uv <= 1; ++uv)
        for (int mode = 0; mode < 3; ++mode) {
            const int w = mode == 2 ? 3828 : 3840;
            const int step = uv + 1;
            const uint8_t *base = input + (mode == 2);
            memset(output, 0xa5, sizeof(output));
            vd2_half_plane(output + 1, 1936, base, 3904, w, 8, uv, mode != 0);
            assert(output[0] == 0xa5);
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 1936; ++x) {
                    int expected = 0xa5;
                    if (x < w / 2) {
                        const int offset = 2 * y * 3904 + 2 * x - (x % step);
                        const uint8_t *r = base + offset;
                        int left = (r[0] + r[3904] + 1) / 2;
                        int right = (r[step] + r[3904 + step] + 1) / 2;
                        expected = (left + right + 1) / 2;
                    }
                    assert(output[1 + y * 1936 + x] == expected);
                }
        }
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

# Run the scaler failure paths from the Kodi patch with injected failures.
# Exercise both an external texture and a temporary, FFmpeg-owned buffer.
image = next((root / "port/diag/patches").glob("0048-*.patch")).read_text(encoding="utf-8")
hunk = image.split("--- a/xbmc/guilib/FFmpegImage.cpp\n")[1].split("\n--- a/")[0]
body = "\n".join(line[1:] for line in hunk.splitlines() if line.startswith((" ", "+")))
body = body[body.index("  auto fail ="):body.rindex("  if (needsCopy)")]
harness = r"""
#include <cassert>
struct Frame { int width=128, height=128, linesize[1]{}; unsigned char* data[1]{}; };
static int fault, tableValue, released;
static bool owned;
constexpr int AVCOL_RANGE_JPEG=1, LOGWARNING=2;
struct CLog { static void LogF(int, const char*, int, int, int, int) {} };
void sws_freeContext(int* ctx) { if (ctx) ++released; }
void av_frame_free(Frame** p) {
    assert(((*p)->data[0] != nullptr) == owned);
    ++released;
    *p = nullptr;
}
int sws_getColorspaceDetails(int* ctx, int** a, int* src, int** b, int* dst, int* br, int* co, int* sa) {
    assert(ctx);
    if (fault == 2) return -1;
    *src = *dst = *br = *co = *sa = 0;
    *a = *b = fault == 3 ? nullptr : &tableValue;
    return 0;
}
int sws_setColorspaceDetails(int* ctx, int* a, int, int* b, int, int, int, int) {
    assert(ctx && a && b && fault > 3);
    return fault == 4 ? -1 : 0;
}
int sws_scale(int* ctx, unsigned char**, int*, int, int, unsigned char**, int*) {
    assert(ctx && fault > 4);
    return fault == 5 ? -1 : fault == 6 ? 64 : 128;
}
bool run(bool needsCopy) {
    Frame in, out;
    Frame *frame = &in, *pictureRGB = &out;
    unsigned char pixel = 0;
    out.data[0] = &pixel;
    int width=128, height=128, range=AVCOL_RANGE_JPEG;
    int* context = fault == 1 ? nullptr : &tableValue;
""" + body + r"""
    return true;
}
int main() {
    for (int i=0; i<2; ++i) {
        owned = i;
        for (fault=1; fault<=7; ++fault) {
            released=0;
            assert(run(owned) == (fault == 7));
            assert(released == (fault == 1 || fault == 7 ? 1 : 2));
        }
    }
}
"""
with tempfile.TemporaryDirectory() as work:
    binary = Path(work) / "test-image"
    subprocess.run(["c++", "-x", "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-no-pie", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                    "-o", str(binary), "-"], input=harness, text=True, check=True)
    subprocess.run([str(binary)], check=True)
