#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
: "${EXPAT_TEST_PREFIX:?Run scripts/build-repository-expat.sh --host-tests}"
TEST="$(mktemp /tmp/ps4-repository-xml.XXXXXX)"
trap 'rm -f "$TEST"' EXIT
EXTRA=()
if [[ -n "${EXPAT_TEST_PREFIX:-}" ]]; then
  EXTRA+=(-I"$EXPAT_TEST_PREFIX/include" -L"$EXPAT_TEST_PREFIX/lib")
fi
c++ -std=c++17 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
  -Wall -Wextra -Werror \
  "${EXTRA[@]}" \
  -I"$ROOT/port/diag/overlay/xbmc/platform/ps4" \
  "$ROOT/tests/ps4-repository-xml.cpp" -lps4repo-expat -ltinyxml2 -lz -o "$TEST"
"$TEST"
if [[ $# -gt 0 ]]; then
  "$TEST" "$1"
  # Verify the parser itself fits in 32 MiB while reading the real official
  # index (about 20 MiB expanded). ASan's virtual mappings cannot be capped.
  c++ -std=c++17 -O2 "${EXTRA[@]}" \
    -I"$ROOT/port/diag/overlay/xbmc/platform/ps4" \
    "$ROOT/tests/ps4-repository-xml.cpp" -lps4repo-expat -ltinyxml2 -lz -o "$TEST"
  (ulimit -v 32768; "$TEST" "$1")
fi
