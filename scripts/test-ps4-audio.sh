#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
work="$(mktemp -d)"
trap 'rm -rf -- "$work"' EXIT
cd "$work"
# Compile the actual patched sink against an asynchronous mock of AudioOut.
for patch in "$root"/port/diag/patches/{0005,0049}-*.patch; do
  git apply --include='xbmc/platform/ps4/PS4AudioSink.*' "$patch"
done
mkdir -p utils orbis
touch orbis/libkernel.h
cat >utils/log.h <<'HEADER'
enum { LOGDEBUG, LOGINFO, LOGERROR };
struct CLog { template<class... T> static void Log(int, const char*, T...) {} };
HEADER
cat >orbis/AudioOut.h <<'HEADER'
enum { ORBIS_USER_SERVICE_USER_ID_SYSTEM, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN,
       ORBIS_AUDIO_OUT_PARAM_FORMAT_FLOAT_MONO, ORBIS_AUDIO_OUT_PARAM_FORMAT_FLOAT_STEREO,
       ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_MONO, ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO };
int sceKernelLoadStartModule(const char*, ...);
int sceAudioOutInit();
int sceAudioOutOpen(int, int, int, int, int, int);
int sceAudioOutClose(int);
int sceAudioOutOutput(int, const void*);
int sceAudioOutSetVolume(int, int, int*);
HEADER
cat >test.cpp <<'CPP'
#include "PS4AudioSink.h"
#include <cassert>
#include <cstring>
extern "C" {
#include "orbis/AudioOut.h"
static int opens, closes, queued, waits, active;
static bool broken;
static const unsigned char* current;
static unsigned char held[4096];
int sceKernelLoadStartModule(const char*, ...) { return 1; }
int sceAudioOutInit() { return 0; }
int sceAudioOutOpen(int, int, int, int n, int hz, int) {
    assert(!active && n == 512 && hz == 48000);
    if (++opens > 8) return -1;
    return active = 100 + opens;
}
int sceAudioOutClose(int h) {
    assert(h && h == active && !current);
    ++closes;
    active = 0;
    return 0;
}
int sceAudioOutSetVolume(int h, int, int*) { assert(h == active); return 0; }
int sceAudioOutOutput(int h, const void* p) {
    assert(h == active && active);
    if (!p) {
        assert(current && std::memcmp(current, held, sizeof held) == 0);
        current = nullptr;
        ++waits;
        return broken ? -1 : 0;
    }
    assert(!current);
    current = static_cast<const unsigned char*>(p);
    std::memcpy(held, p, sizeof held);
    ++queued;
    return 0;
}
}
using kodi::ps4::PS4AudioSink;
int main() {
    unsigned char data[8192];
    for (int i=0; i<32; ++i) {
        PS4AudioSink sink;
        assert(sink.Initialize(48000, 2, true));
        std::memset(data, i, 4096);
        std::memset(data+4096, i+1, 4096);
        assert(sink.Submit(data, 32));
        assert(sink.Submit(data+32, sizeof(data)-32));
        assert(current && current[0] == i+1);
        std::memset(data, 0, sizeof data);
        if (i%2) sink.Shutdown();
    }
    assert(opens == 1 && closes == 0 && queued == 64 && waits == queued);
    PS4AudioSink sink;
    assert(sink.Initialize(48000, 2, true));
    assert(sink.Submit(data, 4096));
    broken = true;
    assert(!sink.Submit(data, 4096));
    sink.Shutdown();
    assert(closes == 1 && !active);
    broken = false;
    assert(sink.Initialize(48000, 2, true));
    assert(opens == 2);
    sink.Shutdown();
    assert(sink.Initialize(48000, 2, false));
    assert(opens == 3 && closes == 2);
    sink.Shutdown();
    PS4AudioSink::Cleanup();
    PS4AudioSink::Cleanup();
    assert(!active && opens == closes);
}
CPP
if [[ "${1:-}" == "--apply-only" ]]; then exit 0; fi
g++ -DPS4 -std=c++17 -Wall -Wextra -Werror -pthread -no-pie \
    -fsanitize=address,undefined -fno-sanitize-recover=all -I. -Ixbmc/platform/ps4 \
    test.cpp xbmc/platform/ps4/PS4AudioSink.cpp -o test-audio
./test-audio
echo 'AudioOut reuse, completion, disposal and failure recovery passed'
