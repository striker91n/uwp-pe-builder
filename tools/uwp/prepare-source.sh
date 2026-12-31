#!/usr/bin/env bash
# Prepare pinned upstream sources + overlay files for a clean CI build.
# Public logs: prints only neutral/relative information.
set -euo pipefail

OVERLAY_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
SRC_DIR="${SRC_DIR:-$OVERLAY_DIR/src}"
WINE_POGUE_DIR="${WINE_POGUE_DIR:-$OVERLAY_DIR/wine-pogue-src}"

EMUPC_TAG="${EMUPC_TAG:-v2.1.4}"
EMUPC_COMMIT="${EMUPC_COMMIT:-0b4dee928be21bcaa24271eb3e5b18f96c3a7b7c}"
WINE_POGUE_COMMIT="${WINE_POGUE_COMMIT:-258ee82ad718322ea7d3311b32f29fd2fd3f9360}"
EMUPC_URL="${EMUPC_URL:-https://github.com/yabdelsa2862-lab/EmuPC.git}"
WINE_POGUE_ARCHIVE="${WINE_POGUE_ARCHIVE:-https://github.com/geoffwoollams/wine-pogue/archive/${WINE_POGUE_COMMIT}.tar.gz}"

say() { printf '[prepare-source] %s\n' "$*"; }

mkdir -p "$SRC_DIR"

# ------------------------------------------------------------------ EmuPC source
if [ ! -d "$SRC_DIR/.git" ]; then
  say "Fetching pinned EmuPC source ($EMUPC_TAG)"
  git init -q "$SRC_DIR"
  git -C "$SRC_DIR" remote add origin "$EMUPC_URL"
  git -C "$SRC_DIR" config advice.detachedHead false
  git -C "$SRC_DIR" fetch -q --depth 1 --filter=blob:none origin "refs/tags/${EMUPC_TAG}"
  # Sparse checkout: only what PE/DXMT builds + entitlements need.
  git -C "$SRC_DIR" sparse-checkout init --no-cone
  cat > "$SRC_DIR/.git/info/sparse-checkout" <<'SPARSE'
/wine/
/build/
/tools/
/patches/
/dxmt/
/madeira-d3d12/
/app/Madeira/Madeira.entitlements
/app/MadeiraJITHelper/MadeiraJITHelper.entitlements
/app/MadeiraMemoryHost/MemoryHost.entitlements
/app/Madeira/i386-windows/
SPARSE
  git -C "$SRC_DIR" checkout -q FETCH_HEAD
fi

actual_commit="$(git -C "$SRC_DIR" rev-parse HEAD)"
if [ "$actual_commit" != "$EMUPC_COMMIT" ]; then
  echo "ERROR: EmuPC checkout is $actual_commit, expected $EMUPC_COMMIT" >&2
  exit 1
fi
say "EmuPC source at $actual_commit"

# ------------------------------------------------------------------ wine-pogue patches
if [ ! -f "$WINE_POGUE_DIR/.commit" ] || [ "$(cat "$WINE_POGUE_DIR/.commit" 2>/dev/null || true)" != "$WINE_POGUE_COMMIT" ]; then
  say "Fetching wine-pogue patches at pinned commit"
  rm -rf "$WINE_POGUE_DIR" "$WINE_POGUE_DIR.part"
  mkdir -p "$WINE_POGUE_DIR.part"
  curl -fsSL --retry 3 -o "$WINE_POGUE_DIR.tar.gz" "$WINE_POGUE_ARCHIVE"
  tar -xzf "$WINE_POGUE_DIR.tar.gz" --strip-components=1 -C "$WINE_POGUE_DIR.part"
  rm -f "$WINE_POGUE_DIR.tar.gz"
  mv "$WINE_POGUE_DIR.part" "$WINE_POGUE_DIR"
  printf '%s\n' "$WINE_POGUE_COMMIT" > "$WINE_POGUE_DIR/.commit"
fi
# Convenience path for recipes that look next to the EmuPC source root.
ln -sfn "$WINE_POGUE_DIR" "$SRC_DIR/wine-pogue-src"
say "wine-pogue patches at $WINE_POGUE_COMMIT"

# ------------------------------------------------------------------ overlay files
say "Staging overlay files"
mkdir -p "$SRC_DIR/tools/uwp" "$SRC_DIR/wine-backport" "$SRC_DIR/modmenu"
cp -a "$OVERLAY_DIR/tools/uwp/." "$SRC_DIR/tools/uwp/"
chmod +x "$SRC_DIR"/tools/uwp/*.sh 2>/dev/null || true
if [ -d "$OVERLAY_DIR/wine-backport" ] && [ -n "$(ls -A "$OVERLAY_DIR/wine-backport" 2>/dev/null)" ]; then
  cp -a "$OVERLAY_DIR/wine-backport/." "$SRC_DIR/wine-backport/"
fi
if [ -d "$OVERLAY_DIR/modmenu" ] && [ -n "$(ls -A "$OVERLAY_DIR/modmenu" 2>/dev/null)" ]; then
  cp -a "$OVERLAY_DIR/modmenu/." "$SRC_DIR/modmenu/"
fi
# Note: overlay/dxmt-patches is intentionally NOT copied over EmuPC's
# build/dxmt-patches; tools/uwp/build-dxmt.sh applies EmuPC's own patches and
# then overlay/dxmt-patches/apply.sh from the overlay checkout.

# Apply a wine-backport/apply.sh hook when provided. It runs with the EmuPC
# source as cwd and EMUPC_SRC / WINE_POGUE_SRC exported. If the build recipe
# applies the backport itself, it can skip this via WINE_BACKPORT_SKIP_APPLY=1.
if [ -f "$OVERLAY_DIR/wine-backport/apply.sh" ] && [ "${WINE_BACKPORT_SKIP_APPLY:-0}" != "1" ]; then
  say "Applying wine-backport/apply.sh"
  ( cd "$SRC_DIR" && EMUPC_SRC="$SRC_DIR" WINE_POGUE_SRC="$WINE_POGUE_DIR" OVERLAY_DIR="$OVERLAY_DIR" \
      bash "$SRC_DIR/wine-backport/apply.sh" )
fi

# ------------------------------------------------------------------ llvm-mingw
os="$(uname -s)"
arch="$(uname -m)"
case "${os}-${arch}" in
  Linux-x86_64)
    TC_NAME="llvm-mingw-20260421-ucrt-ubuntu-22.04-x86_64"
    TC_SHA="f8b8cce779affeab47bcaec6ce6e9e768b166094a366123ef64b2d0b389cc121"
    TC_PROBE="i686-w64-mingw32-clang"
    ;;
  Darwin-arm64)
    TC_NAME="llvm-mingw-20260421-ucrt-macos-universal"
    TC_SHA="bd85a3975723815cef28dbbd2ca2cb0c926f6b348a12a0453f39f7af273cb3f7"
    TC_PROBE="arm64ec-w64-mingw32-clang"
    ;;
  *)
    echo "ERROR: unsupported host ${os}-${arch}" >&2
    exit 1
    ;;
esac
TC_DIR="$SRC_DIR/toolchains/$TC_NAME"
if [ ! -x "$TC_DIR/bin/$TC_PROBE" ]; then
  say "Downloading pinned llvm-mingw ($TC_NAME)"
  mkdir -p "$SRC_DIR/toolchains"
  archive="$SRC_DIR/toolchains/$TC_NAME.tar.xz"
  curl -fsSL --retry 3 -o "$archive.part" \
    "https://github.com/mstorsjo/llvm-mingw/releases/download/20260421/$TC_NAME.tar.xz"
  if command -v sha256sum >/dev/null 2>&1; then
    printf '%s  %s\n' "$TC_SHA" "$archive.part" | sha256sum -c -
  else
    printf '%s  %s\n' "$TC_SHA" "$archive.part" | shasum -a 256 -c -
  fi
  tar -xJf "$archive.part" -C "$SRC_DIR/toolchains"
  rm -f "$archive.part"
fi
if [ "$os" = "Linux" ]; then
  # EmuPC's build/wine-i386/build.sh expects the macOS directory name.
  ln -sfn "$TC_NAME" "$SRC_DIR/toolchains/llvm-mingw-20260421-ucrt-macos-universal"
fi
say "llvm-mingw ready: $TC_NAME"

say "Source tree prepared in src/"
