#!/usr/bin/env bash
# Applies (or reverts) the overlay DXMT patches on an EmuPC dxmt source tree.
#
#   apply.sh [--revert] [DXMT_DIR]
#
# DXMT_DIR defaults to $EMUPC_DIR/dxmt, or <overlay>/../EmuPC/dxmt.
# The patches sit on top of EmuPC 2.1.4's dxmt, which already carries
# EmuPC's own build/dxmt-patches (0001..0008). They only change PE-side
# sources (dxgi_factory.cpp and d3d11_swapchain.cpp); nothing unix-side.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
ACTION=apply
if [ "${1:-}" = "--revert" ]; then
    ACTION=revert
    shift
fi
DXMT="${1:-${EMUPC_DIR:-$ROOT/../EmuPC}/dxmt}"
if [ ! -d "$DXMT/src/dxgi" ] || [ ! -d "$DXMT/src/d3d11" ]; then
    echo "dxmt-patches: no dxmt source at $DXMT (set EMUPC_DIR or pass the dxmt dir)" >&2
    exit 2
fi

shopt -s nullglob
patches=("$HERE"/[0-9]*.patch)
if [ ${#patches[@]} -eq 0 ]; then
    echo "dxmt-patches: no patches found" >&2
    exit 0
fi

STAMP="$DXMT/.overlay-dxmt-patches"

if [ "$ACTION" = revert ]; then
    for ((i = ${#patches[@]} - 1; i >= 0; i--)); do
        p="${patches[$i]}"
        if patch -p1 -R --batch --forward --dry-run -d "$DXMT" < "$p" >/dev/null 2>&1; then
            patch -p1 -R --batch --forward -d "$DXMT" < "$p" >/dev/null
            echo "dxmt-patches: reverted $(basename "$p")"
        fi
    done
    rm -f "$STAMP"
    exit 0
fi

if [ -f "$STAMP" ]; then
    echo "dxmt-patches: already applied ($STAMP)"
    exit 0
fi

# Already present without the stamp (e.g. a prepared source archive): the last
# patch's unique symbols in both files identify the full set.
if grep -q "maybe_load_inproc_plugin" "$DXMT/src/dxgi/dxgi_factory.cpp" 2>/dev/null &&
   grep -q "DXGI_MATRIX_3X2_F matrix_" "$DXMT/src/d3d11/d3d11_swapchain.cpp" 2>/dev/null; then
    echo "dxmt-patches: already present in $DXMT"
    touch "$STAMP"
    exit 0
fi

for p in "${patches[@]}"; do
    name="$(basename "$p")"
    if patch -p1 -R --batch --forward --dry-run -d "$DXMT" < "$p" >/dev/null 2>&1; then
        echo "dxmt-patches: $name already applied"
    elif patch -p1 --batch --forward --dry-run -d "$DXMT" < "$p" >/dev/null 2>&1; then
        patch -p1 --batch --forward -d "$DXMT" < "$p" >/dev/null
        echo "dxmt-patches: applied $name"
    else
        echo "dxmt-patches: $name does not apply to $DXMT" >&2
        exit 1
    fi
done
touch "$STAMP"
