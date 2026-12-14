#!/usr/bin/env bash
# Piers ABI, linked into Kodi: OpenOrbis does not provide a usable dlopen.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
: "${KODI_BUILD_DIR:?Set KODI_BUILD_DIR}"
DEPS="${DEPS_PS4:-${HOME}/kodi-deps-ps4}"
SRC="${ISA_SRC:-/tmp/inputstream.adaptive}"
BUILD="${ISA_BUILD:-/tmp/inputstream.adaptive-build}"
COMMIT=ba7c48115cbb913e10681a4a0eafe653b7f15319
if [[ ! -d "$SRC/.git" ]]; then
  git clone --single-branch --branch Piers https://github.com/xbmc/inputstream.adaptive.git "$SRC"
fi
git -C "$SRC" fetch origin "$COMMIT"
git -C "$SRC" checkout --detach "$COMMIT"
git -C "$SRC" reset --hard "$COMMIT"
git -C "$SRC" apply "$ROOT/port/addons/inputstream.adaptive/0001-orbis-static.patch"

# Header-only JSON dependency. Never add /usr/include to the cross compiler.
JSON_INCLUDE="$DEPS/include/isa-json"
JSON_SHA=aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63
if ! printf '%s  %s\n' "$JSON_SHA" "$JSON_INCLUDE/nlohmann/json.hpp" | sha256sum --check --status; then
  mkdir -p "$JSON_INCLUDE/nlohmann"
  curl -fsSL --retry 3 https://raw.githubusercontent.com/nlohmann/json/v3.12.0/single_include/nlohmann/json.hpp \
    -o "$JSON_INCLUDE/nlohmann/json.hpp"
fi
printf '%s  %s\n' "$JSON_SHA" "$JSON_INCLUDE/nlohmann/json.hpp" | sha256sum --check --status
cmake -S "$SRC" -B "$BUILD" \
  -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/ps4sdk-direct.cmake" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$KODI_BUILD_DIR/build;$DEPS" \
  -DKODI_BUILD_DIR="$KODI_BUILD_DIR" \
  -DNLOHMANNJSON_INCLUDE_DIR="$JSON_INCLUDE" \
  -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=OFF -DENABLE_INTERNAL_BENTO4=ON
cmake --build "$BUILD" -j"${JOBS:-$(nproc)}" -- -k
mkdir -p "$DEPS/lib"
cp "$BUILD/inputstream.adaptive.a" "$DEPS/lib/"
cp "$BUILD/lib/mpegts/libmpegts.a" "$DEPS/lib/libisa-mpegts.a"
cp "$BUILD/lib/webm_parser/libwebm_parser.a" "$DEPS/lib/libisa-webm_parser.a"
cp "$BUILD/bento4/install/lib/libap4.a" "$DEPS/lib/"

ADDON="$KODI_BUILD_DIR/addons/inputstream.adaptive"
mkdir -p "$ADDON"
cp "$BUILD/inputstream.adaptive/addon.xml" "$ADDON/"
cp "$SRC/inputstream.adaptive/"{icon.png,fanart.jpg} "$ADDON/"
cp -a "$SRC/inputstream.adaptive/resources" "$ADDON/"
if [[ -f "$BUILD/inputstream.adaptive/resources/settings.xml" ]]; then
  cp "$BUILD/inputstream.adaptive/resources/settings.xml" "$ADDON/resources/"
fi
python3 - "$ADDON/addon.xml" <<'PY'
from pathlib import Path
import sys, xml.etree.ElementTree as ET
p = Path(sys.argv[1])
t = ET.parse(p)
root = t.getroot()
assert root.get('id') == 'inputstream.adaptive'
assert root.get('version') == '22.3.24'
extension = root.find("extension[@point='kodi.inputstream']")
assert extension is not None
# Kodi selects library_freebsd for the PS4 platform; LoadDll dispatches this
# installed add-on to its statically linked implementation before opening it.
for attr in list(extension.attrib):
    if attr.startswith('library_'):
        del extension.attrib[attr]
extension.set('library_freebsd', 'inputstream.adaptive.a')
root.find("extension[@point='xbmc.addon.metadata']/platform").text = 'freebsd'
t.write(p, encoding='utf-8', xml_declaration=True)
PY
# Fail before linking if SDK globals/entry points were not isolated from PVR.
nm --defined-only "$DEPS/lib/inputstream.adaptive.a" > "$BUILD/defined-symbols.txt"
grep -q ' T PS4ISA_ADDON_Create$' "$BUILD/defined-symbols.txt"
if grep -Eq ' T ADDON_Create$|_ZN4kodi5addon10CAddonBase11m_interfaceE' "$BUILD/defined-symbols.txt"; then
  echo 'InputStream SDK symbols collide with another built-in add-on' >&2
  exit 1
fi
echo 'InputStream Adaptive 22.3.24 built: DASH/HLS, ClearKey; no Widevine CDM on PS4.'
