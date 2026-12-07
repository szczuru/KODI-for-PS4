#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TEST="$(mktemp /tmp/ps4-repository-xml.XXXXXX)"
trap 'rm -f "$TEST"' EXIT
c++ -std=c++17 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
  -Wall -Wextra -Werror \
  -I"$ROOT/port/diag/overlay/xbmc/platform/ps4" \
  "$ROOT/tests/ps4-repository-xml.cpp" -lexpat -ltinyxml2 -lz -o "$TEST"
"$TEST"
if [[ $# -gt 0 ]]; then "$TEST" "$1"; fi
