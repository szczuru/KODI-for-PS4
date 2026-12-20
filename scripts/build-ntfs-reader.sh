#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
if [[ "${1:-}" == --test ]]; then
  cc -std=gnu11 -g -O1 -D_FILE_OFFSET_BITS=64 -DHAVE_TIME_H=1 -DHAVE_SYS_STAT_H=1 \
    -I/usr/include/ntfs-3g -Itools/ntfs -fsanitize=address,undefined -no-pie \
    -fno-sanitize-recover=all tools/ntfs/ntfs-reader.c tests/ps4-ntfs.c \
    -lntfs-3g -o "$work/check"
  truncate -s 48M "$work/vol"
  mkntfs -FQ -s 512 -L TEST "$work/vol" >/dev/null
  python3 -c 'import sys; sys.stdout.buffer.write(bytes(range(251))*5000)' > "$work/data"
  ntfscp -f "$work/vol" "$work/data" '/Zażółć 100% #1.mkv'
  sha256sum "$work/vol" > "$work/sums"
  "$work/check" "$work/vol" "$work/data"
  sha256sum -c "$work/sums"
  exit 0
fi

# Only the NTFS-3G library, license and PS4 configuration from this snapshot.
commit=c39fdbad3d6ea79b0919b4b4bc7265126014859f
tree=d14f10063f365f2fc902f78ec2fe0fc2b12ccd8d
prefix="$DEPS_PS4"
archive="$prefix/lib/libps4ntfs.a"
mkdir -p "$prefix/lib" "$prefix/include" "$prefix/share/licenses/ntfs-3g"
key="$(sha256sum "$0" tools/ntfs/ntfs-reader.{c,h} | sha256sum | cut -d' ' -f1)"
if [[ -s "$archive" && -e "$prefix/include/ntfs-reader.h" && -f "$archive.key" && "$(cat "$archive.key")" == "$key" ]]; then
  exit 0
fi
git init -q "$work/src"
git -C "$work/src" fetch --quiet --depth=1 https://github.com/laroping/ps4hub.git "$commit"
subdir=ps4hub/third_party/ntfs-3g
[[ "$(git -C "$work/src" rev-parse "FETCH_HEAD:$subdir")" == "$tree" ]]
git -C "$work/src" checkout -q FETCH_HEAD -- "$subdir"
src="$work/src/$subdir"
cp "$src/ps4_config.h" "$work/config.h"
flags=(--target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -march=btver2
       -fdata-sections -ffunction-sections -O2 -std=gnu11 -nostdinc
       -isysroot "$PS4SDK" -isystem "$PS4SDK/include" -isystem "$(clang -print-resource-dir)/include"
       -I"$src/include/ntfs-3g" -I"$src/include" -I"$work" -include "$work/config.h"
       -DHAVE_CONFIG_H -D__BSD_VISIBLE=1 -D_BSD_SOURCE=1 -DNTFS_DISABLE_DEBUG_LOGGING
       -DPS4_NTFS_TARGET=1 -D__ORBIS__=1)
for file in "$src"/libntfs-3g/*.c; do
  [[ "$file" != */win32_io.c ]] || continue
  clang "${flags[@]}" -Wno-everything -c "$file" -o "$work/$(basename "$file").o"
done
clang "${flags[@]}" -c tools/ntfs/ntfs-reader.c -o "$work/reader.o"
llvm-ar rcs "$work/libps4ntfs.a" "$work"/*.o
cp "$work/libps4ntfs.a" "$archive"
cp tools/ntfs/ntfs-reader.h "$prefix/include/"
cp "$src"/COPYING* "$prefix/share/licenses/ntfs-3g/"
echo "$key" > "$archive.key"
