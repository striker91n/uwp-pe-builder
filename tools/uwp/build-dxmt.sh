#!/usr/bin/env bash
# Builds the patched DXMT i386 PE DLLs for EmuPC 2.1.4's WoW64 farm:
#   dxgi.dll   (CreateSwapChainForCoreWindow / ForComposition + in-proc loader)
#   d3d11.dll  (SetMatrixTransform / GetMatrixTransform)
#
# Runs on a macOS runner (DXMT's meson build invokes xcrun metal for shader
# headers). No EmuPC native/Xcode build is needed; no unix-side DXMT change.
#
# Environment:
#   EMUPC_DIR       EmuPC 2.1.4 source tree (default: <overlay>/../EmuPC)
#   OUT_DIR         artifact directory (default: <overlay>/build/dxmt-i386)
#   DXMT_BUILD_DIR  meson build dir (default: $EMUPC_DIR/dxmt/build-pe-i386)
#   TOOLCHAIN       llvm-mingw bin dir (default: $EMUPC_DIR/toolchains/llvm-mingw*/bin)
#   FULL=1          first seed EmuPC's full build/wine-i386/build.sh (slow;
#                   populates wine/build-i386 + dxmt/build-pe-i386 + headers)
#   JOBS            parallel compile jobs (default: sysctl hw.ncpu)
#   CCACHE_DIR, CCACHE_MAXSIZE  compiler cache location/size
#   DXMT_RECONFIGURE=1  replace an existing build dir that was not configured
#                   with ccache (fresh meson setup with a ccache cross file)
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"      # overlay/
EMUPC_DIR="${EMUPC_DIR:-$ROOT/../EmuPC}"
if [ ! -d "$EMUPC_DIR/dxmt" ]; then
    echo "build-dxmt: EmuPC source not found at $EMUPC_DIR (set EMUPC_DIR)" >&2
    exit 2
fi
EMUPC_DIR="$(cd "$EMUPC_DIR" && pwd)"
DXMT_DIR="$EMUPC_DIR/dxmt"
DXMT_BUILD_DIR="${DXMT_BUILD_DIR:-$DXMT_DIR/build-pe-i386}"
OUT_DIR="${OUT_DIR:-$ROOT/build/dxmt-i386}"
JOBS="${JOBS:-$(sysctl -n hw.ncpu 2>/dev/null || echo 4)}"

if [ "$(uname -s)" != "Darwin" ]; then
    echo "build-dxmt: must run on macOS (DXMT meson invokes xcrun metal); no native build happens on Linux" >&2
    exit 2
fi
if ! command -v meson >/dev/null 2>&1 || ! command -v ninja >/dev/null 2>&1; then
    echo "build-dxmt: meson and ninja must be in PATH" >&2
    exit 2
fi

# --- compiler / strip toolchain -------------------------------------------
TOOLCHAIN="${TOOLCHAIN:-}"
if [ -z "$TOOLCHAIN" ]; then
    for d in "$EMUPC_DIR"/toolchains/llvm-mingw*/bin; do
        if [ -x "$d/i686-w64-mingw32-strip" ] && [ -x "$d/i686-w64-mingw32-clang++" ]; then
            TOOLCHAIN="$d"
            break
        fi
    done
fi
if [ -z "$TOOLCHAIN" ] || [ ! -x "$TOOLCHAIN/i686-w64-mingw32-strip" ]; then
    echo "build-dxmt: llvm-mingw (i686-w64-mingw32) not found; set TOOLCHAIN or unpack it under $EMUPC_DIR/toolchains" >&2
    exit 2
fi
STRIP="$TOOLCHAIN/i686-w64-mingw32-strip"
CC="$TOOLCHAIN/i686-w64-mingw32-clang"
CXX="$TOOLCHAIN/i686-w64-mingw32-clang++"

# --- ccache ---------------------------------------------------------------
export CCACHE_DIR="${CCACHE_DIR:-$ROOT/build/ccache}"
export CCACHE_MAXSIZE="${CCACHE_MAXSIZE:-5G}"
export CCACHE_COMPILERCHECK="${CCACHE_COMPILERCHECK:-content}"
export CCACHE_BASEDIR="${CCACHE_BASEDIR:-$EMUPC_DIR}"
export CCACHE_SLOPPINESS="${CCACHE_SLOPPINESS:-time_macros,include_file_mtime,include_file_ctime}"
HAVE_CCACHE=0
if command -v ccache >/dev/null 2>&1; then
    HAVE_CCACHE=1
    mkdir -p "$CCACHE_DIR"
    echo "== ccache $(ccache --version | head -n 1) dir=$CCACHE_DIR max=$CCACHE_MAXSIZE"
    ccache -s || true
else
    echo "!! ccache not in PATH: DXMT will build without a compiler cache" >&2
fi

sha256_of() {
    if command -v shasum >/dev/null 2>&1; then shasum -a 256 "$1" | awk '{print $1}';
    else sha256sum "$1" | awk '{print $1}'; fi
}

# --- patches (EmuPC's own first, then overlay/dxmt-patches) ----------------
PATCH_DIR="${DXMT_PATCHES_DIR:-$ROOT/dxmt-patches}"
if [ ! -f "$PATCH_DIR/apply.sh" ] && [ -n "${OVERLAY_DIR:-}" ]; then
    PATCH_DIR="$OVERLAY_DIR/dxmt-patches"
fi
if [ ! -f "$PATCH_DIR/apply.sh" ]; then
    echo "build-dxmt: dxmt-patches/apply.sh not found (set DXMT_PATCHES_DIR)" >&2
    exit 2
fi
if [ -f "$EMUPC_DIR/build/dxmt-patches/apply.sh" ]; then
    bash "$EMUPC_DIR/build/dxmt-patches/apply.sh" || \
        echo "build-dxmt: note: EmuPC dxmt-patches/apply.sh returned non-zero (already applied?)"
fi
bash "$PATCH_DIR/apply.sh" "$DXMT_DIR"

# --- setup the meson build dir if needed -----------------------------------
meson_setup_dxmt() {
    local cross="$EMUPC_DIR/wine/build-i386/dxmt-cross-i386.txt"
    if [ ! -d "$EMUPC_DIR/wine/build-i386" ]; then
        echo "build-dxmt: $EMUPC_DIR/wine/build-i386 missing: seed it with FULL=1 (EmuPC build/wine-i386/build.sh) or restore the CI cache" >&2
        exit 2
    fi
    if [ "$HAVE_CCACHE" = 1 ]; then
        cat > "$cross" <<EOF
[binaries]
c = ['ccache', '$CC']
cpp = ['ccache', '$CXX']
ar = '$TOOLCHAIN/i686-w64-mingw32-ar'
strip = '$STRIP'
windres = '$TOOLCHAIN/i686-w64-mingw32-windres'
dlltool = '$TOOLCHAIN/i686-w64-mingw32-dlltool'

[properties]
needs_exe_wrapper = true

[host_machine]
system = 'windows'
cpu_family = 'x86'
cpu = 'i686'
endian = 'little'
EOF
    else
        cat > "$cross" <<EOF
[binaries]
c = '$CC'
cpp = '$CXX'
ar = '$TOOLCHAIN/i686-w64-mingw32-ar'
strip = '$STRIP'
windres = '$TOOLCHAIN/i686-w64-mingw32-windres'
dlltool = '$TOOLCHAIN/i686-w64-mingw32-dlltool'

[properties]
needs_exe_wrapper = true

[host_machine]
system = 'windows'
cpu_family = 'x86'
cpu = 'i686'
endian = 'little'
EOF
    fi
    SDKROOT="$(xcrun --sdk macosx --show-sdk-path)" meson setup \
        --cross-file "$cross" --native-file "$DXMT_DIR/build-osx.txt" \
        --buildtype release -Dwine_build_path="$EMUPC_DIR/wine/build-i386" \
        -Dwine_builtin_dll=true "$DXMT_BUILD_DIR" "$DXMT_DIR"
}

if [ "${FULL:-0}" = 1 ]; then
    echo "== FULL=1: seeding EmuPC i386 build tree (Wine farm + DXMT; this is the slow first run)"
    # EmuPC's script expects llvm-mingw at toolchains/llvm-mingw-20260421-ucrt-macos-universal.
    bash "$EMUPC_DIR/build/wine-i386/build.sh"
    # EmuPC's full build configured DXMT without ccache; recreate that build
    # directory with the ccache cross file when requested (DXMT_RECONFIGURE=1).
    if [ "$HAVE_CCACHE" = 1 ] && ! grep -q "ccache" "$DXMT_BUILD_DIR/build.ninja" 2>/dev/null; then
        if [ "${DXMT_RECONFIGURE:-0}" = 1 ]; then
            echo "== recreating DXMT build dir with ccache after FULL seed"
            rm -rf "$DXMT_BUILD_DIR"
            meson_setup_dxmt
        else
            echo "!! $DXMT_BUILD_DIR was configured without ccache; set DXMT_RECONFIGURE=1 to recreate it with ccache" >&2
        fi
    fi
elif [ ! -f "$DXMT_BUILD_DIR/build.ninja" ]; then
    echo "== no meson build dir at $DXMT_BUILD_DIR; setting up from the existing wine/build-i386 tree"
    meson_setup_dxmt
elif [ "$HAVE_CCACHE" = 1 ] && ! grep -q "ccache" "$DXMT_BUILD_DIR/build.ninja" 2>/dev/null; then
    if [ "${DXMT_RECONFIGURE:-0}" = 1 ]; then
        echo "== existing build dir was not configured with ccache; recreating it (DXMT_RECONFIGURE=1)"
        rm -rf "$DXMT_BUILD_DIR"
        meson_setup_dxmt
    else
        echo "!! $DXMT_BUILD_DIR was configured without ccache; set DXMT_RECONFIGURE=1 to recreate it with ccache" >&2
    fi
fi

# --- compile the two i386 targets ------------------------------------------
# Re-run the overlay patch step in case FULL=1 re-ran EmuPC's apply (no-op if already applied).
bash "$PATCH_DIR/apply.sh" "$DXMT_DIR" >/dev/null

# Use ninja directly: meson compile's target-name matching rejected the
# output path names ("target not found") on the runner's Meson version,
# while ninja accepts the generated output paths directly.
ninja -C "$DXMT_BUILD_DIR" -j "$JOBS" \
    src/dxgi/dxgi.dll src/d3d11/d3d11.dll

mkdir -p "$OUT_DIR"
: > "$OUT_DIR/SHA256SUMS"
for name in dxgi d3d11; do
    src="$DXMT_BUILD_DIR/src/$name/$name.dll"
    if [ ! -f "$src" ]; then
        echo "build-dxmt: built target missing: $src" >&2
        exit 1
    fi
    "$STRIP" --strip-debug -o "$OUT_DIR/$name.dll" "$src"
    printf '%s  %s\n' "$(sha256_of "$OUT_DIR/$name.dll")" "$name.dll" >> "$OUT_DIR/SHA256SUMS"
done
echo "== DXMT i386 artifacts in $OUT_DIR"
cat "$OUT_DIR/SHA256SUMS"

if [ "$HAVE_CCACHE" = 1 ]; then
    echo "== ccache statistics"
    ccache -s || true
fi
