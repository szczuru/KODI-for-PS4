#!/usr/bin/env bash
# Small, separately cached dependency for streaming repository XML on PS4.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
COMMIT=bbdb35e85b68284cb20ad8876c56e9b80175babb # Expat 2.11.0
WORK="$(mktemp -d /tmp/ps4-repository-expat.XXXXXX)"
trap 'rm -rf "$WORK"' EXIT
NATIVE_TEST=0
CMAKE_ARGS=()
if [[ "${1:-}" == "--host-tests" ]]; then
  NATIVE_TEST=1
  DEPS="$WORK/install"
else
  DEPS="${DEPS_PS4:?DEPS_PS4 is required}"
  CMAKE_ARGS+=(-DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/ps4sdk-direct.cmake")
fi
STAMP="$DEPS/lib/ps4-repository-expat.commit"
KEY="$COMMIT-$(sha256sum "$ROOT/scripts/isolate-repository-expat.py" | cut -d' ' -f1)"
if [[ -f "$STAMP" && "$(cat "$STAMP")" == "$KEY" &&
      -f "$DEPS/lib/libps4repo-expat.a" && -f "$DEPS/include/ps4repo-expat.h" ]]; then
  exit 0
fi
git init -q "$WORK/source"
git -C "$WORK/source" fetch -q --depth 1 https://github.com/libexpat/libexpat "$COMMIT"
git -C "$WORK/source" checkout -q FETCH_HEAD
cmake -S "$WORK/source/expat" -B "$WORK/build" \
  "${CMAKE_ARGS[@]}" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$DEPS" \
  -DEXPAT_SHARED_LIBS=OFF -DEXPAT_BUILD_TOOLS=OFF \
  -DEXPAT_BUILD_EXAMPLES=OFF -DEXPAT_BUILD_TESTS=OFF -DEXPAT_BUILD_DOCS=OFF \
  -DEXPAT_DTD=OFF -DEXPAT_GE=OFF -DEXPAT_NS=OFF \
  -DEXPAT_DEV_URANDOM=ON \
  -DEXPAT_WITH_GETRANDOM=OFF -DEXPAT_WITH_SYS_GETRANDOM=OFF \
  -DEXPAT_WITH_LIBBSD=OFF
cmake --build "$WORK/build" -j"${JOBS:-2}"
cmake --install "$WORK/build"
python3 "$ROOT/scripts/isolate-repository-expat.py" "$DEPS/lib/libexpat.a" \
  "$DEPS/lib/libps4repo-expat.a" "$DEPS/include/ps4repo-expat.h"
printf '%s\n' "$KEY" > "$STAMP"
if [[ "$NATIVE_TEST" == 1 ]]; then
  curl -fsSL --retry 3 https://mirrors.kodi.tv/addons/piers/addons.xml.gz \
    -o "$WORK/addons.xml.gz"
  EXPAT_TEST_PREFIX="$DEPS" bash "$ROOT/scripts/test-repository-xml.sh" "$WORK/addons.xml.gz"
fi
