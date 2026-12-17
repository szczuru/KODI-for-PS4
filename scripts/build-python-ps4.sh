#!/usr/bin/env bash
#
# build-python-ps4.sh — Cross-build CPython 3.14 for the PS4 (Orbis).
#
# Kodi embeds CPython for Python addons.  This script builds a static
# libpython3.14.a, its headers and its standard library under
# $DEPS_PS4 (default /tmp/kodi-deps-ps4).  It is idempotent: if the library
# is already installed it does nothing unless --force is passed.
#
# Usage: ./scripts/build-python-ps4.sh [--force]
#
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PS4SDK="${PS4SDK:-${OO_PS4_TOOLCHAIN:-/opt/ps4/sdk}}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEPS_PS4="${DEPS_PS4:-/tmp/kodi-deps-ps4}"
STAGE_SDK="${PS4_INCLUDE_COPY:-${HOME}/kodi-build-deps/ps4sdk-include-copy}"
VERSION="${PYTHON_VERSION:-3.14.6}"
SRC="${PYTHON_PS4_SRC:-/tmp/python-ps4/Python-${VERSION}}"
BUILD="${PYTHON_PS4_BUILD:-/tmp/python-ps4/build-${VERSION}}"
TOOLS="$REPO_ROOT/tools/python-ps4"
HOST_PYTHON="${HOST_PYTHON:-$(command -v python3.14 || command -v python3)}"

FORCE=0
[[ "${1:-}" == "--force" ]] && FORCE=1

log() { printf '\033[1;36m[python]\033[0m %s\n' "$*"; }
die() { printf '\033[1;31m[fail]\033[0m %s\n' "$*" >&2; exit 1; }

[[ -d "$PS4SDK/include" ]] || die "PS4 SDK not found at $PS4SDK (set PS4SDK=...)"
[[ -n "$HOST_PYTHON" && -x "$HOST_PYTHON" ]] || die "host python3 not found"

STAMP="$DEPS_PS4/lib/python-ps4.sha256"
KEY="$(sha256sum "$0" "$TOOLS"/*.* | sha256sum | cut -d' ' -f1)"
if [[ $FORCE -eq 0 && -f "$STAMP" && "$(cat "$STAMP")" == "$KEY" && -f "$DEPS_PS4/lib/libpython3.14.a" &&
      -f "$DEPS_PS4/include/python3.14/Python.h" &&
      -d "$DEPS_PS4/lib/python3.14" ]]; then
  log "libpython3.14 already installed in $DEPS_PS4"
  exit 0
fi

log "CPython $VERSION -> $DEPS_PS4"
rm -rf "$SRC" "$BUILD"
mkdir -p "$(dirname "$SRC")" "$BUILD"

archive="/tmp/python-ps4/Python-${VERSION}.tar.xz"
mkdir -p "$(dirname "$archive")"
if [[ ! -f "$archive" ]]; then
  curl -L --fail -o "$archive" \
    "https://www.python.org/ftp/python/${VERSION}/Python-${VERSION}.tar.xz" \
    || die "cannot download CPython $VERSION"
fi
tar xf "$archive" -C "$(dirname "$SRC")"

log "aplicando parches Orbis"
patch -d "$SRC" -p1 --forward < "$TOOLS/cpython-${VERSION}-orbis.patch" \
  || die "CPython patch failed"
# La instrumentación de getpath escribe la excepción real en
# /data/kodi/python-getpath.log; sin ella solo se ve el genérico
# "error evaluating path".
patch -d "$SRC" -p1 --forward < "$TOOLS/cpython-${VERSION}-getpath-debug.patch" \
  || die "CPython getpath debug patch failed"
# Orbis rechaza SOCK_CLOEXEC/SOCK_NONBLOCK en socket()/accept4()/socketpair()
# con EPROTONOSUPPORT (43), igual que libcurl; no pasar esos flags.
patch -d "$SRC" -p1 --forward < "$TOOLS/cpython-${VERSION}-orbis-socket.patch" \
  || die "CPython Orbis socket patch failed"
# Orbis no implementa uname(): os.uname() devuelve ENOSYS y platform.uname()
# rompe service.xbmc.versioncheck.  Tratarlo como "no disponible".
patch -d "$SRC" -p1 --forward < "$TOOLS/cpython-${VERSION}-platform-orbis.patch" \
  || die "CPython Orbis platform patch failed"

patch -d "$SRC" -p1 --forward < "$TOOLS/cpython-${VERSION}-orbis-open-cloexec.patch" \
  || die "CPython Orbis file descriptor patch failed"

# Match Kodi's SQLite dotfile locking on Orbis.
patch -d "$SRC" -p1 --forward < "$TOOLS/cpython-${VERSION}-orbis-sqlite-vfs.patch" \
  || die "CPython Orbis SQLite VFS patch failed"

patch -d "$SRC" -p1 --forward < "$TOOLS/cpython-${VERSION}-orbis-thread-clock.patch" \
  || die "CPython Orbis thread clock patch failed"

patch -d "$SRC" -p1 --forward < "$TOOLS/cpython-$VERSION-orbis-addon-runtime.patch" \
  || die "CPython Orbis add-on runtime patch failed"

CLANG_RES="$(clang -print-resource-dir)"
# libc.a has 4-byte wchar_t wide functions for Kodi's C++ (see
# scripts/patch-libc-wchar.sh).  CPython is 2-byte here, so route its wide
# calls to the private implementations in tools/python-ps4/ps4_wchar.c.
WCHAR_RENAMES="-Dwcslen=_Py_ps4_wcslen -Dwmemcpy=_Py_ps4_wmemcpy \
-Dwmemmove=_Py_ps4_wmemmove -Dwmemset=_Py_ps4_wmemset \
-Dwmemcmp=_Py_ps4_wmemcmp -Dwmemchr=_Py_ps4_wmemchr \
-Dwcscpy=_Py_ps4_wcscpy -Dwcsncpy=_Py_ps4_wcsncpy \
-Dwcscmp=_Py_ps4_wcscmp -Dwcsncmp=_Py_ps4_wcsncmp \
-Dwcschr=_Py_ps4_wcschr -Dwcsrchr=_Py_ps4_wcsrchr \
-Dwcstok=_Py_ps4_wcstok -Dwcstol=_Py_ps4_wcstol \
-Dwcscoll=_Py_ps4_wcscoll -Dwcsxfrm=_Py_ps4_wcsxfrm \
-Dwcsftime=_Py_ps4_wcsftime \
-Dmbrtowc=_Py_ps4_mbrtowc -Dmbsrtowcs=_Py_ps4_mbsrtowcs \
-Dwcrtomb=_Py_ps4_wcrtomb -Dwcsrtombs=_Py_ps4_wcsrtombs \
-Dmbstowcs=_Py_ps4_mbstowcs -Dwcstombs=_Py_ps4_wcstombs \
-Dmbrlen=_Py_ps4_mbrlen -Dmbsinit=_Py_ps4_mbsinit"
CFLAGS="--target=x86_64-pc-freebsd12-elf -fPIC -fshort-wchar -fno-builtin-wcslen -funwind-tables \
-nostdinc -isysroot $PS4SDK -isystem $PS4SDK/include \
-isystem $PS4SDK/include/c++/v1 -isystem $STAGE_SDK \
-isystem $CLANG_RES/include -I$DEPS_PS4/include -D__ORBIS__ -D_BSD_SOURCE \
-D_XOPEN_SOURCE=700 -D_POSIX_C_SOURCE=200809L $WCHAR_RENAMES"
# The SDK's resolvconf.o needs sceNetGetDnsInfo even in configure tests.
# A false negative selects CPython's fake_getaddrinfo, which calls the
# non-reentrant gethostbyname with the GIL released.
LDFLAGS="-nostdlib -fuse-ld=lld -pie -Wl,-m,elf_x86_64 \
-Wl,--script,$PS4SDK/link.x -Wl,--eh-frame-hdr -L$PS4SDK/lib \
-L$DEPS_PS4/lib -lc -lkernel -lc++ -lSceNet -lSceNetCtl"

(
  cd "$BUILD"
  CONFIG_SITE="$TOOLS/config.site" \
  CC=clang CXX=clang++ AR=llvm-ar RANLIB=llvm-ranlib \
  CFLAGS="$CFLAGS" CXXFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS" \
  PKG_CONFIG_PATH="$DEPS_PS4/lib/pkgconfig" \
  "$SRC/configure" \
    --host=x86_64-unknown-freebsd12 \
    --build=x86_64-pc-linux-gnu \
    --with-build-python="$HOST_PYTHON" \
    --disable-shared --without-ensurepip --disable-test-modules \
    --with-openssl="$DEPS_PS4" --without-readline --disable-ipv6 \
    > configure.log 2>&1 || { tail -40 configure.log; die "CPython configure failed"; }

  for feature in HAVE_GETADDRINFO HAVE_GETNAMEINFO HAVE_GETHOSTBYNAME_R_6_ARG; do
    grep -qx "#define $feature 1" pyconfig.h || {
      grep -E 'getaddrinfo|getnameinfo|gethostbyname_r|sceNetGetDnsInfo' configure.log | tail -15
      die "Orbis Python resolver probe failed: $feature"
    }
  done

  cp "$TOOLS/Setup.local" Modules/Setup.local

  log "compilando libpython3.14.a"
  make -j"$(nproc)" libpython3.14.a CFLAGS="$CFLAGS -include $TOOLS/ps4_stat_fix.h" > build.log 2>&1 \
    || { tail -60 build.log; die "CPython build failed"; }

  # Verify the calls emitted for _socket itself, independently of other
  # libraries in Kodi which also use the SDK resolver.
  llvm-nm --undefined-only Modules/socketmodule.o > socket-imports.txt
  for symbol in getaddrinfo freeaddrinfo getnameinfo gethostbyname_r gethostbyaddr_r; do
    grep -Eq " U ${symbol}$" socket-imports.txt || die "Missing native _socket import: $symbol"
  done
  if grep -Eq ' U (gethostbyname2?|gethostbyaddr)$' socket-imports.txt; then
    die "Unsafe non-reentrant lookup in _socket"
  fi
  log "Verified native Python DNS and reentrant host lookups"

  # libmpdec and HACL are static helper archives in a normal shared build.
  # Merge them into libpython for the static PS4 link, renaming the libmpdec
  # objects so they cannot collide with Python's own context.o.
  tmp_mpd="$(mktemp -d)"
  for f in Modules/_decimal/libmpdec/*.o; do
    cp "$f" "$tmp_mpd/mpd_$(basename "$f")"
  done
  tmp_expat="$(mktemp -d)"
  for f in Modules/expat/*.o; do
    cp "$f" "$tmp_expat/expat_$(basename "$f")"
  done
  # Private 2-byte wchar_t helpers (see the top of the file).
  tmp_wchar="$(mktemp -d)"
  clang $CFLAGS -fno-builtin -c "$TOOLS/ps4_wchar.c" -o "$tmp_wchar/ps4_wchar.o" \
    || die "CPython wchar_t helpers failed to compile"
  llvm-ar rcs libpython3.14.a "$tmp_mpd"/*.o "$tmp_expat"/*.o \
    "$tmp_wchar/ps4_wchar.o" Modules/_hacl/*.o
  rm -rf "$tmp_mpd" "$tmp_expat" "$tmp_wchar"

  log "instalando headers, librería y stdlib"
  mkdir -p "$DEPS_PS4/include/python3.14" "$DEPS_PS4/lib/python3.14"
  cp -a "$SRC"/Include/. "$DEPS_PS4/include/python3.14/"
  cp pyconfig.h "$DEPS_PS4/include/python3.14/"
  cp libpython3.14.a "$DEPS_PS4/lib/"
  cp -a "$SRC"/Lib/. "$DEPS_PS4/lib/python3.14/"
  if [[ -f "$ROOT_DIR/port/python/sitecustomize.py" ]]; then
    cp "$ROOT_DIR/port/python/sitecustomize.py" "$DEPS_PS4/lib/python3.14/"
  fi
  find "$DEPS_PS4/lib/python3.14" -type d -name '__pycache__' \
    -prune -exec rm -rf {} + 2>/dev/null || true
)

log "instalado: $DEPS_PS4/lib/libpython3.14.a"
log "stdlib:    $DEPS_PS4/lib/python3.14"

printf '%s\n' "$KEY" > "$STAMP"
