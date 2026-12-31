#!/usr/bin/env bash
# Build a patched wine-pogue source tree (Wine 12.0-rc3 + wine-pogue patches)
# and apply the UWP PE backport overlay modifications.
#
# usage: prepare-pogue-tree.sh <out-tree> <wine-pogue-repo-dir> <wine-backport-dir>
# The Wine 12.0-rc3 tarball is fetched once into $CACHE_DIR (default next to out-tree).
set -euo pipefail

OUT="${1:?output tree path}"
POGUE_SRC="${2:?wine-pogue source/patches dir}"
BACKPORT="${3:?wine-backport overlay dir}"
CACHE_DIR="${CACHE_DIR:-$(dirname "$OUT")/.cache}"

WINE_VERSION=12.0-rc3
WINE_TARBALL="wine-${WINE_VERSION}.tar.xz"
WINE_URL="https://dl.winehq.org/wine/source/12.0/${WINE_TARBALL}"
WINE_SHA256="99e8c611ad69ceeabc62862d9bea4b11e8b81d8e3c3f9dcdf503311dfd3b60e5"

say() { printf '[pogue-tree] %s\n' "$*"; }

if [ ! -d "$POGUE_SRC/patches/wine" ]; then
    echo "ERROR: wine-pogue patches not found in $POGUE_SRC" >&2
    exit 1
fi

mkdir -p "$CACHE_DIR"
TAR="$CACHE_DIR/$WINE_TARBALL"
if [ ! -f "$TAR" ] || ! printf '%s  %s\n' "$WINE_SHA256" "$TAR" | sha256sum -c - >/dev/null 2>&1; then
    say "Fetching Wine ${WINE_VERSION} source tarball"
    curl -fsSL --retry 3 -o "$TAR.part" "$WINE_URL"
    printf '%s  %s\n' "$WINE_SHA256" "$TAR.part" | sha256sum -c -
    mv -f "$TAR.part" "$TAR"
fi

rm -rf "$OUT"
mkdir -p "$OUT"
say "Extracting Wine ${WINE_VERSION}"
tar -xJf "$TAR" -C "$OUT" --strip-components=1

say "Applying wine-pogue patches"
LOG="$CACHE_DIR/pogue-patch.log"
: > "$LOG"
failed=0
for p in "$POGUE_SRC"/patches/wine/*.patch; do
    if patch -d "$OUT" -p1 -s --batch --forward --no-backup-if-mismatch < "$p" >>"$LOG" 2>&1; then
        :
    else
        base="$(basename "$p")"
        case "$base" in
            # Binary font patch needed by pogueoverlay.rc at configure/makedep time:
            # plain `patch` cannot apply GIT binary patches; git apply --binary can.
            1737-*)
                say "  applying binary patch $base with git apply --binary"
                # Stop git from discovering a parent repository (CI workspace);
                # run outside any repo so paths apply relative to $OUT.
                if ! (cd "$OUT" && GIT_CEILING_DIRECTORIES="$(dirname "$OUT")" git apply --binary "$p"); then
                    echo "ERROR: binary patch failed: $base" >&2
                    failed=1
                    break
                fi
                ;;
            # binary icon/logo and win16 runtime download patches are not used by PE modules
            0469-*|0524-*) ;;
            *) echo "ERROR: patch failed: $base" >&2; tail -20 "$LOG" >&2; failed=1; break ;;
        esac
    fi
done
if [ "$failed" != 0 ]; then
    exit 1
fi
# Drop any rejects/backups from ignored binary patches.
find "$OUT" \( -name '*.rej' -o -name '*.orig' \) -type f -delete

if [ ! -f "$OUT/dlls/windows.ui.xaml/xbf.c" ] || [ ! -f "$OUT/dlls/twinapi.appcore/core_gen.c" ]; then
    echo "ERROR: wine-pogue patches did not produce expected UWP sources" >&2
    exit 1
fi
printf '%s\n' "258ee82ad718322ea7d3311b32f29fd2fd3f9360" > "$OUT/.wine-pogue-commit"

say "Applying wine-backport overlay patches and files"
for p in "$BACKPORT"/patches/pogue/*.patch; do
    [ -f "$p" ] || continue
    # Strict reverse check: --batch makes GNU patch ignore -R and return 0 on
    # an unapplied patch ("Unreversed patch detected! Ignoring -R."), so do
    # not use --batch for the reverse dry-run.
    if patch -d "$OUT" -p1 -R --dry-run --fuzz=0 --no-backup-if-mismatch < "$p" >/dev/null 2>&1; then
        say "  $(basename "$p") already applied"
    else
        if ! patch -d "$OUT" -p1 --batch --forward --fuzz=0 --no-backup-if-mismatch < "$p"; then
            echo "ERROR: overlay pogue patch failed to apply: $(basename "$p")" >&2
            exit 1
        fi
        if ! patch -d "$OUT" -p1 -R --dry-run --fuzz=0 --no-backup-if-mismatch < "$p" >/dev/null 2>&1; then
            echo "ERROR: overlay pogue patch verification failed: $(basename "$p")" >&2
            exit 1
        fi
    fi
done
if [ -d "$BACKPORT/files/pogue" ]; then
    cp -a "$BACKPORT/files/pogue/." "$OUT/"
fi
say "pogue tree ready: $OUT"
