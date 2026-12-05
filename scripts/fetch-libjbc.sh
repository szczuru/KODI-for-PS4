#!/usr/bin/env bash
# Source dependency for mounting host media inside the application's sandbox.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
REV=4dd18714fa7af7e15813d6a11537b60bb8c6f79c
DEST="$ROOT/build/libjbc"
if [[ ! -d "$DEST/.git" ]]; then
  git clone https://github.com/sleirsgoevy/ps4-libjbc.git "$DEST"
fi
git -C "$DEST" checkout --detach "$REV"
[[ "$(git -C "$DEST" rev-parse HEAD)" == "$REV" ]]
