#!/usr/bin/env bash
# Builds the in-process Asphalt 8 mod menu DLL (i386 PE) for EmuPC's WoW64 farm.
# Uses ccache when available. Linux or macOS (llvm-mingw cross compiler).
#
# Environment:
#   OUT_DIR      output directory (default: <overlay>/build/modmenu)
#   TOOLCHAIN    llvm-mingw bin dir with i686-w64-mingw32-clang++
#                (default: first <overlay>/../toolchains/llvm-mingw*/bin match)
#   CCACHE_DIR, CCACHE_MAXSIZE   compiler cache location/size
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"      # overlay/
OUT_DIR="${OUT_DIR:-$ROOT/build/modmenu}"
SRC="$ROOT/modmenu/src/main.cpp"
if [ ! -f "$SRC" ]; then
    echo "build-modmenu: missing source $SRC" >&2
    exit 2
fi

TOOLCHAIN="${TOOLCHAIN:-}"
if [ -z "$TOOLCHAIN" ]; then
    for d in "$ROOT"/../toolchains/llvm-mingw*/bin; do
        if [ -x "$d/i686-w64-mingw32-clang++" ]; then
            TOOLCHAIN="$d"
            break
        fi
    done
fi
if [ -z "$TOOLCHAIN" ] || [ ! -x "$TOOLCHAIN/i686-w64-mingw32-clang++" ]; then
    echo "build-modmenu: i686-w64-mingw32-clang++ not found; set TOOLCHAIN" >&2
    exit 2
fi
CXX="$TOOLCHAIN/i686-w64-mingw32-clang++"
STRIP="$TOOLCHAIN/i686-w64-mingw32-strip"

# --- ccache ---------------------------------------------------------------
export CCACHE_DIR="${CCACHE_DIR:-$ROOT/build/ccache}"
export CCACHE_MAXSIZE="${CCACHE_MAXSIZE:-2G}"
export CCACHE_COMPILERCHECK="${CCACHE_COMPILERCHECK:-content}"
export CCACHE_BASEDIR="${CCACHE_BASEDIR:-$ROOT}"
export CCACHE_SLOPPINESS="${CCACHE_SLOPPINESS:-time_macros,include_file_mtime,include_file_ctime}"
CXX_CMD=("$CXX")
if command -v ccache >/dev/null 2>&1; then
    mkdir -p "$CCACHE_DIR"
    CXX_CMD=(ccache "$CXX")
    echo "== ccache $(ccache --version | head -n 1) dir=$CCACHE_DIR max=$CCACHE_MAXSIZE"
    ccache -s || true
else
    echo "!! ccache not in PATH: building without a compiler cache" >&2
fi

mkdir -p "$OUT_DIR"
"${CXX_CMD[@]}" -O2 -std=c++17 -shared -static-libgcc -static-libstdc++ \
    -DUNICODE -D_UNICODE -DA8MOD_INPROC -Wl,--kill-at \
    -o "$OUT_DIR/Asphalt8ModMenu.dll" "$SRC" \
    -luser32 -lgdi32 -lshell32 -lcomctl32
if [ -x "$STRIP" ]; then
    "$STRIP" --strip-debug "$OUT_DIR/Asphalt8ModMenu.dll"
fi
# Freeze PE timestamps (PE header + debug directory) to the device-tested
# build's value so the CI artifact is byte-identical to the tested DLL.
PE_TIMESTAMP="${PE_TIMESTAMP:-0x6b369784}"
if [ -f "$ROOT/tools/uwp/normalize-pe-timestamp.py" ]; then
    python3 "$ROOT/tools/uwp/normalize-pe-timestamp.py" \
        "$OUT_DIR/Asphalt8ModMenu.dll" "$PE_TIMESTAMP"
fi

if command -v shasum >/dev/null 2>&1; then
    ( cd "$OUT_DIR" && shasum -a 256 Asphalt8ModMenu.dll > SHA256SUMS )
else
    ( cd "$OUT_DIR" && sha256sum Asphalt8ModMenu.dll > SHA256SUMS )
fi
echo "== mod menu DLL in $OUT_DIR"
cat "$OUT_DIR/SHA256SUMS"
if command -v ccache >/dev/null 2>&1; then
    echo "== ccache statistics"
    ccache -s || true
fi
