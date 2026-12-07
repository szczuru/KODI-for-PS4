#!/usr/bin/env bash
# Small, separately cached dependency for streaming repository XML on PS4.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEPS="${DEPS_PS4:?DEPS_PS4 is required}"
COMMIT=4575e52f83e0d6d7bd24939eab8952bbc7bc358f # Expat 2.7.3
STAMP="$DEPS/lib/ps4-repository-expat.commit"
if [[ -f "$STAMP" && "$(cat "$STAMP")" == "$COMMIT" &&
      -f "$DEPS/lib/libexpat.a" && -f "$DEPS/include/expat.h" ]]; then
  exit 0
fi
WORK="$(mktemp -d /tmp/ps4-repository-expat.XXXXXX)"
trap 'rm -rf "$WORK"' EXIT
git init -q "$WORK/source"
git -C "$WORK/source" fetch -q --depth 1 https://github.com/libexpat/libexpat "$COMMIT"
git -C "$WORK/source" checkout -q FETCH_HEAD
cmake -S "$WORK/source/expat" -B "$WORK/build" \
  -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/ps4sdk-direct.cmake" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$DEPS" \
  -DEXPAT_SHARED_LIBS=OFF -DEXPAT_BUILD_TOOLS=OFF \
  -DEXPAT_BUILD_EXAMPLES=OFF -DEXPAT_BUILD_TESTS=OFF -DEXPAT_BUILD_DOCS=OFF \
  -DEXPAT_DTD=OFF -DEXPAT_GE=OFF -DEXPAT_NS=OFF \
  -DEXPAT_WITH_GETRANDOM=OFF -DEXPAT_WITH_SYS_GETRANDOM=OFF \
  -DEXPAT_WITH_LIBBSD=OFF -DEXPAT_WITH_MINGW_GETRANDOM=OFF
cmake --build "$WORK/build" -j"${JOBS:-2}"
cmake --install "$WORK/build"
printf '%s\n' "$COMMIT" > "$STAMP"
