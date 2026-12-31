#!/usr/bin/env bash
# Create ccache compiler wrappers for the Linux build jobs (host + llvm-mingw).
# No ccache data or wrapper files are committed; CCACHE_DIR lives in the
# workspace (.ccache, gitignored) and is managed by actions/cache.
set -euo pipefail

OVERLAY_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
SRC_DIR="${SRC_DIR:-$OVERLAY_DIR/src}"
WRAP_DIR="${WRAP_DIR:-$OVERLAY_DIR/dist/ccache-wrappers/bin}"
CCACHE_BIN="$(command -v ccache || true)"
[ -n "$CCACHE_BIN" ] || { echo "ERROR: ccache not installed" >&2; exit 1; }
mkdir -p "$WRAP_DIR"

# Host compiler wrappers (used by Wine host tools/configure and meson native).
for name in gcc g++ cc c++ clang clang++ x86_64-linux-gnu-gcc x86_64-linux-gnu-g++; do
  real="$(command -v "$name" 2>/dev/null || true)"
  [ -n "$real" ] || continue
  case "$real" in "$WRAP_DIR"/*) continue ;; esac
  cat > "$WRAP_DIR/$name" <<EOF
#!/bin/sh
exec "$CCACHE_BIN" "$real" "\$@"
EOF
  chmod 0755 "$WRAP_DIR/$name"
done

# On Linux, expose a ccache-wrapped llvm-mingw toolchain under the directory
# name EmuPC's build/wine-i386/build.sh expects, so cross compiles hit ccache
# even if the recipe prepends its own toolchain directory to PATH.
if [ "$(uname -s)" = "Linux" ]; then
  REAL_BIN="${LLVM_MINGW_BIN:-$SRC_DIR/toolchains/llvm-mingw-20260421-ucrt-ubuntu-22.04-x86_64/bin}"
  [ -x "$REAL_BIN/i686-w64-mingw32-clang" ] || { echo "ERROR: llvm-mingw bin missing" >&2; exit 1; }
  WTC="$SRC_DIR/toolchains/ccache-llvm-mingw"
  rm -rf "$WTC"
  mkdir -p "$WTC/bin"
  for p in "$REAL_BIN"/*; do
    name="$(basename "$p")"
    case "$name" in
      clang|clang++|*-clang|*-clang++|*-gcc|*-g++|*-cpp|*-cc|*-c++)
        cat > "$WTC/bin/$name" <<EOF
#!/bin/sh
exec "$CCACHE_BIN" "$p" "\$@"
EOF
        chmod 0755 "$WTC/bin/$name"
        ;;
      *)
        ln -s "$p" "$WTC/bin/$name"
        ;;
    esac
  done
  ln -sfn "ccache-llvm-mingw" "$SRC_DIR/toolchains/llvm-mingw-20260421-ucrt-macos-universal"
  if [ -n "${GITHUB_PATH:-}" ]; then
    printf '%s\n' "$WTC/bin" >> "$GITHUB_PATH"
  fi
fi

if [ -n "${GITHUB_PATH:-}" ]; then
  printf '%s\n' "$WRAP_DIR" >> "$GITHUB_PATH"
fi
echo "ccache wrappers ready ($("$CCACHE_BIN" --version | head -n 1))"
