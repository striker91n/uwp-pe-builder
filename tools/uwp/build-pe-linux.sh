#!/usr/bin/env bash
# Build the i386 Wine PE modules for the UWP PE backport on Linux.
#
# Runs from the prepared workspace (`src/` in CI):
#   tools/uwp/build-pe-linux.sh [module ...]
# With no arguments it builds all modules in the whitelist. Module names are
# Wine source directory names (e.g. windows.ui.xaml, twinapi.appcore, uwpweb).
#
# Inputs:
#   - EmuPC 2.1.4 Wine 11.4 fork source at $SRC/wine (patched in place with
#     wine-backport/patches/emupc, built in $SRC/wine/build-i386)
#   - wine-pogue patched Wine 12.0-rc3 source tree built under .uwp-work
#   - pinned llvm-mingw i686 toolchain under toolchains/ (installed by
#     tools/uwp/prepare-source.sh)
#   - ccache (required unless ALLOW_NO_CCACHE=1)
#
# Outputs (unstripped sources stay in the build trees; copied DLLs are stripped):
#   - $SRC/app/Madeira/i386-windows/*.dll  (collected by the CI workflow)
#   - <workspace>/dist/uwp-i386/*.dll      (collected by the CI workflow)
#   - <workspace>/dist/pe/i386-windows/*.dll (per the build recipe)
# No proprietary files, game data, Microsoft runtime files or private paths are
# read or written by this script.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"

# Locate the prepared EmuPC source tree (contains wine/configure).
if [ -n "${EMUPC_SRC:-}" ] && [ -f "$EMUPC_SRC/wine/configure" ]; then
    SRC="$(cd "$EMUPC_SRC" && pwd)"
elif [ -f "$ROOT/wine/configure" ]; then
    SRC="$ROOT"
elif [ -f "$ROOT/src/wine/configure" ]; then
    SRC="$(cd "$ROOT/src" && pwd)"
else
    echo "ERROR: cannot locate EmuPC source tree with wine/configure (set EMUPC_SRC)" >&2
    exit 1
fi

# Locate the wine-backport overlay.
if [ -d "$ROOT/wine-backport/patches" ]; then
    BACKPORT="$ROOT/wine-backport"
elif [ -d "$SRC/wine-backport/patches" ]; then
    BACKPORT="$SRC/wine-backport"
else
    echo "ERROR: wine-backport overlay not found next to the source tree" >&2
    exit 1
fi

# Workspace root used for dist/ outputs.
if [ -d "$ROOT/../src" ] || [ -d "$ROOT/../wine-pogue-src" ]; then
    WORKSPACE_ROOT="$(cd "$ROOT/.." && pwd)"
else
    WORKSPACE_ROOT="$ROOT"
fi

WORK_DIR="${WORK_DIR:-$SRC/.uwp-work}"
APP_FARM="${APP_FARM:-$SRC/app/Madeira/i386-windows}"
DIST_UWP="${DIST_UWP:-$WORKSPACE_ROOT/dist/uwp-i386}"
DIST_PE="${PE_OUT:-$WORKSPACE_ROOT/dist/pe/i386-windows}"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"

# Module lists (kept in sync with wine-backport/README.md).
POGUE_MODULES=(
    twinapi.appcore
    windows.ui.xaml
    windows.ui
    windows.storage.applicationdata
    windows.storage
    windows.applicationmodel
    windows.web
    wpnapps
    wintypes
    cryptowinrt
    microsoft.xbox
    geolocation
    threadpoolwinrt
    windows.system.profile.systemid
    windows.security.authentication.onlineid
    windows.security.credentials.ui.userconsentverifier
    windows.ui.core.textinput
    windows.devices.enumeration
    windows.globalization
    windows.graphics
    windows.networking
    windows.networking.connectivity
    windows.networking.hostname
    windows.media
    windows.media.devices
    windows.media.mediacontrol
    windows.media.playback.mediaplayer
    uwpweb
    bcrypt
)
EMUPC_MODULES=(
    combase
    kernelbase
    xaudio2_8
    msxml3
    shcore
)

if [ $# -gt 0 ]; then
    REQUESTED=("$@")
else
    REQUESTED=("${EMUPC_MODULES[@]}" "${POGUE_MODULES[@]}")
fi

in_list() {
    local needle="$1"; shift
    local x
    for x in "$@"; do [ "$x" = "$needle" ] && return 0; done
    return 1
}

SEL_POGUE=()
SEL_EMUPC=()
for m in "${REQUESTED[@]}"; do
    case "$m" in
        *.dll|*/*)
            echo "ERROR: module name must be a Wine dll directory name without .dll: $m" >&2
            exit 2
            ;;
    esac
    if in_list "$m" "${POGUE_MODULES[@]}"; then
        SEL_POGUE+=("$m")
    elif in_list "$m" "${EMUPC_MODULES[@]}"; then
        SEL_EMUPC+=("$m")
    else
        echo "ERROR: unknown module: $m" >&2
        echo "Known modules: ${EMUPC_MODULES[*]} ${POGUE_MODULES[*]}" >&2
        exit 2
    fi
done

# ------------------------------------------------------------------ toolchain
TC_NAME="llvm-mingw-20260421-ucrt-ubuntu-22.04-x86_64"
TC_DIR="${LLVM_MINGW_DIR:-}"
if [ -z "$TC_DIR" ]; then
    for cand in \
        "$ROOT/toolchains/$TC_NAME" \
        "$ROOT/../toolchains/$TC_NAME" \
        "$WORKSPACE_ROOT/toolchains/$TC_NAME" \
        "$ROOT/toolchains/llvm-mingw-20260421-ucrt-macos-universal"; do
        if [ -x "$cand/bin/i686-w64-mingw32-strip" ]; then TC_DIR="$cand"; break; fi
    done
fi
if [ -z "$TC_DIR" ] || [ ! -x "$TC_DIR/bin/i686-w64-mingw32-strip" ]; then
    echo "ERROR: pinned llvm-mingw i686 toolchain not found (run tools/uwp/prepare-source.sh or set LLVM_MINGW_DIR)" >&2
    exit 1
fi
TC_BIN="$TC_DIR/bin"
STRIP="$TC_BIN/i686-w64-mingw32-strip"
mkdir -p "$WORK_DIR"

# ------------------------------------------------------------------ ccache
# Builds must use ccache. If ccache is available, put wrapper scripts for the
# i686 cross compilers in the workspace and prepend them to PATH so both Wine
# configure and make resolve the wrapped compilers. The real toolchain stays
# next in PATH for utilities (strip, windres, dlltool, ar, ...).
if command -v ccache >/dev/null 2>&1; then
    CCACHE_WRAP="$WORK_DIR/ccache-bin"
    mkdir -p "$CCACHE_WRAP"
    rm -f "$CCACHE_WRAP"/i686-w64-mingw32-*
    for tool in i686-w64-mingw32-gcc i686-w64-mingw32-g++ \
                i686-w64-mingw32-clang i686-w64-mingw32-clang++ \
                i686-w64-mingw32-c++ i686-w64-mingw32-cc; do
        if [ -x "$TC_BIN/$tool" ]; then
            printf '#!/bin/sh\nexec ccache "%s" "$@"\n' "$TC_BIN/$tool" > "$CCACHE_WRAP/$tool"
            chmod +x "$CCACHE_WRAP/$tool"
        fi
    done
    export CCACHE_DIR="${CCACHE_DIR:-$WORK_DIR/ccache}"
    export CCACHE_MAXSIZE="${CCACHE_MAXSIZE:-2G}"
    export CCACHE_COMPILERCHECK=content
    export CCACHE_BASEDIR="${CCACHE_BASEDIR:-$ROOT}"
    export CCACHE_NOHASHDIR=1
    mkdir -p "$CCACHE_DIR"
    export PATH="$CCACHE_WRAP:$TC_BIN:$PATH"
    CCACHE_ENABLED=1
    echo "== ccache enabled: CCACHE_DIR=$CCACHE_DIR CCACHE_MAXSIZE=$CCACHE_MAXSIZE CCACHE_BASEDIR=$CCACHE_BASEDIR =="
    ccache -s 2>/dev/null || true
else
    if [ "${ALLOW_NO_CCACHE:-0}" = "1" ]; then
        echo "WARNING: ccache not found; ALLOW_NO_CCACHE=1 set, continuing without ccache" >&2
        export PATH="$TC_BIN:$PATH"
        CCACHE_ENABLED=0
    else
        echo "ERROR: ccache is required for builds (install ccache or set ALLOW_NO_CCACHE=1)" >&2
        exit 1
    fi
fi
if [ "$CCACHE_ENABLED" = 1 ]; then
    command -v i686-w64-mingw32-gcc | sed 's/^/ccache wrapper: /'
fi

# ------------------------------------------------------------------ helpers
apply_patch_set() {
    local dir="$1" patchdir="$2"
    local p
    for p in "$patchdir"/*.patch; do
        [ -f "$p" ] || continue
        # Strict reverse check: do NOT use --batch here. GNU patch with
        # `-R --dry-run --batch` ignores -R when the patch is not applied yet
        # and exits 0 ("Unreversed patch detected! Ignoring -R."), which made
        # every patch look "already applied" and built pristine sources.
        if patch -d "$dir" -p1 -R --dry-run --fuzz=0 --no-backup-if-mismatch < "$p" >/dev/null 2>&1; then
            echo "  already applied: $(basename "$p")"
        else
            echo "  applying: $(basename "$p")"
            if ! patch -d "$dir" -p1 --batch --forward --fuzz=0 --no-backup-if-mismatch < "$p"; then
                echo "ERROR: patch failed to apply cleanly: $(basename "$p")" >&2
                exit 1
            fi
            # Verify it is now applied (reverse check must pass strictly).
            if ! patch -d "$dir" -p1 -R --dry-run --fuzz=0 --no-backup-if-mismatch < "$p" >/dev/null 2>&1; then
                echo "ERROR: patch verification failed after apply: $(basename "$p")" >&2
                exit 1
            fi
        fi
    done
}

require_source() {
    local file="$1" marker="$2"
    if ! grep -qF -- "$marker" "$file"; then
        echo "ERROR: patched source $file lacks marker: $marker" >&2
        exit 1
    fi
}

require_source_absent() {
    local file="$1" marker="$2"
    if grep -qF -- "$marker" "$file"; then
        echo "ERROR: patched source $file still contains marker: $marker" >&2
        exit 1
    fi
}

binary_has_string() {
    python3 -c 'import sys
data = open(sys.argv[1], "rb").read()
text = sys.argv[2]
raise SystemExit(0 if (text.encode() in data or text.encode("utf-16le") in data) else 1)' "$1" "$2"
}

require_binary_string() {
    local file="$1" marker="$2"
    if ! binary_has_string "$file" "$marker"; then
        echo "ERROR: built $(basename "$file") lacks compiled marker: $marker" >&2
        exit 1
    fi
}

require_binary_string_absent() {
    local file="$1" marker="$2"
    if binary_has_string "$file" "$marker"; then
        echo "ERROR: built $(basename "$file") still contains compiled marker: $marker" >&2
        exit 1
    fi
}

configure_wine_tree() {
    local tree="$1" build="$2"
    if [ ! -f "$build/config.status" ]; then
        echo "== configure i386 tree: $tree =="
        mkdir -p "$build"
        (
            cd "$build"
            "$tree/configure" \
                --enable-archs=i386 \
                --without-x \
                --without-vulkan \
                --without-freetype \
                --without-gnutls \
                --disable-tests \
                --enable-winegstreamer
        )
    fi
}

prepare_chmod() {
    local tree="$1" mod="$2"
    if [ ! -f "$tree/dlls/$mod/Makefile.in" ]; then
        echo "ERROR: module source missing: $tree/dlls/$mod/Makefile.in" >&2
        return 1
    fi
    return 0
}

copy_stripped_dll() {
    local built="$1" name="$2"
    if [ ! -f "$built" ]; then
        echo "ERROR: expected build output missing: $built" >&2
        return 1
    fi
    local tmp="$WORK_DIR/$name.stripped"
    cp -f "$built" "$tmp"
    "$STRIP" --strip-debug "$tmp"
    chmod 0644 "$tmp"
    # Prove the patched code was actually compiled (not a cached/stale object).
    case "$name" in
        combase)
            require_binary_string "$tmp" "AppxManifest.xml"
            require_binary_string "$tmp" "InProcessServer"
            require_binary_string "$tmp" "Software\\Wine\\WindowsRuntime\\Packages\\"
            require_binary_string "$tmp" "microsoft.xbox.dll"
            require_binary_string "$tmp" "wpnapps.dll"
            require_binary_string "$tmp" "fail-fast"
            ;;
        kernelbase)
            require_binary_string "$tmp" "AppxManifest.xml"
            require_binary_string "$tmp" "package manifest in %s."
            ;;
        xaudio2_8)
            require_binary_string "$tmp" "XAudio2: COM multi-threaded apartment"
            ;;
        msxml3)
            require_binary_string "$tmp" "no network access, reporting an error for %s."
            ;;
        shcore)
            require_binary_string "$tmp" "iface %p, data %p, size %lu, read %p."
            ;;
        wpnapps)
            require_binary_string_absent "$tmp" "__wine_init_unix_call"
            ;;
        twinapi.appcore)
            # The warning text still mentions "InjectTouchInput"; check the PE
            # import table, not a raw string (patched calls go to the local
            # uwp_inject_touch_input stub).
            if ! python3 "$SCRIPT_DIR/check_imports.py" "$tmp" user32.dll InjectTouchInput absent; then
                echo "ERROR: built twinapi.appcore still imports user32!InjectTouchInput" >&2
                exit 1
            fi
            ;;
        uwpweb)
            require_binary_string "$tmp" "web view not available"
            ;;
        windows.web)
            require_binary_string "$tmp" "freeing content %p."
            ;;
        bcrypt)
            require_binary_string "$tmp" "SymCryptCallbackRandom"
            ;;
    esac
    local dest
    for dest in "$APP_FARM" "$DIST_UWP" "$DIST_PE"; do
        mkdir -p "$dest"
        cp -f "$tmp" "$dest/$name.dll"
    done
    rm -f "$tmp"
    printf 'built %-55s %8s bytes\n' "$name.dll" "$(wc -c < "$APP_FARM/$name.dll" | tr -d ' ')"
}

build_module_targets() {
    local tree="$1" build="$2"
    shift 2
    [ $# -gt 0 ] || return 0
    echo "== make $(printf '%s ' "$@")=="
    make -C "$build" -j"$JOBS" "$@"
}

# ------------------------------------------------------------------ EmuPC modules
if [ ${#SEL_EMUPC[@]} -gt 0 ]; then
    if [ ! -f "$SRC/wine/configure" ]; then
        echo "ERROR: EmuPC wine source missing at $SRC/wine" >&2
        exit 1
    fi
    echo "== Applying EmuPC 11.4 backport patches =="
    apply_patch_set "$SRC/wine" "$BACKPORT/patches/emupc"

    if in_list combase "${SEL_EMUPC[@]}"; then
        require_source "$SRC/wine/dlls/combase/roapi.c" "AppxManifest.xml"
        require_source "$SRC/wine/dlls/combase/roapi.c" "InProcessServer"
        require_source "$SRC/wine/dlls/combase/roapi.c" "register_current_package"
        require_source "$SRC/wine/dlls/combase/roapi.c" "RoFailFastWithErrorContext"
        require_source "$SRC/wine/dlls/combase/roapi.c" "RaiseFailFastException"
        require_source "$SRC/wine/dlls/combase/combase.spec" "@ stdcall RoFailFastWithErrorContext(long)"
        require_source "$SRC/wine/dlls/combase/combase.spec" "__wine_set_application_sta"
    fi
    if in_list kernelbase "${SEL_EMUPC[@]}"; then
        require_source "$SRC/wine/dlls/kernelbase/version.c" "package manifest in %s."
        require_source "$SRC/wine/dlls/kernelbase/version.c" "AppxManifest.xml"
        require_source "$SRC/wine/dlls/kernelbase/version.c" "GetCurrentPackagePath"
        require_source "$SRC/wine/include/appmodel.h" "PACKAGE_FAMILY_NAME_MAX_LENGTH"
    fi
    if in_list xaudio2_8 "${SEL_EMUPC[@]}"; then
        require_source "$SRC/wine/libs/faudio/src/FAudio_platform_win32.c" "CoInitializeEx(NULL, COINIT_MULTITHREADED)"
    fi
    if in_list msxml3 "${SEL_EMUPC[@]}"; then
        require_source "$SRC/wine/dlls/msxml3/Makefile.in" "httprequest2.c"
        require_source "$SRC/wine/dlls/msxml3/factory.c" "clsid_free_threaded_xmlhttp60"
        require_source "$SRC/wine/dlls/msxml3/httprequest2.c" "httprequest2_Send"
    fi
    if in_list shcore "${SEL_EMUPC[@]}"; then
        require_source "$SRC/wine/dlls/shcore/Makefile.in" "rastream.c"
        require_source "$SRC/wine/dlls/shcore/shcore.spec" "@ stdcall CreateStreamOverRandomAccessStream(ptr ptr ptr)"
        require_source "$SRC/wine/dlls/shcore/rastream.c" "CreateStreamOverRandomAccessStream"
    fi

    EMU_BUILD="$SRC/wine/build-i386"
    configure_wine_tree "$SRC/wine" "$EMU_BUILD"

    # The source checkout is fresh on every run while build-i386 comes from
    # the Actions cache. Remove compiled objects of patched modules (and the
    # FAudio static library linked into xaudio2_8) so make cannot reuse an
    # object built from pristine source.
    for m in "${SEL_EMUPC[@]}"; do
        if [ -d "$EMU_BUILD/dlls/$m" ]; then
            find "$EMU_BUILD/dlls/$m" -type f \( -name '*.o' -o -name '*.a' -o -name '*.dll' \) -delete
        fi
    done
    if in_list xaudio2_8 "${SEL_EMUPC[@]}" && [ -d "$EMU_BUILD/libs/faudio" ]; then
        find "$EMU_BUILD/libs/faudio" -type f \( -name '*.o' -o -name '*.a' \) -delete
    fi

    echo "== Building EmuPC tree host tools and headers =="
    make -C "$EMU_BUILD" -j"$JOBS" tools/all tools/widl/all tools/winebuild/all include/all

    EMU_TARGETS=()
    for m in "${SEL_EMUPC[@]}"; do
        prepare_chmod "$SRC/wine" "$m"
        EMU_TARGETS+=("dlls/$m/i386-windows/$m.dll")
    done
    build_module_targets "$SRC/wine" "$EMU_BUILD" "${EMU_TARGETS[@]}"
    for m in "${SEL_EMUPC[@]}"; do
        copy_stripped_dll "$EMU_BUILD/dlls/$m/i386-windows/$m.dll" "$m"
    done
fi

# ------------------------------------------------------------------ wine-pogue modules
if [ ${#SEL_POGUE[@]} -gt 0 ]; then
    # Locate wine-pogue patch repository (prepared by tools/uwp/prepare-source.sh);
    # download the pinned archive into the workspace if absent.
    POGUE_SRC="${WINE_POGUE_SRC:-}"
    if [ -z "$POGUE_SRC" ] || [ ! -d "$POGUE_SRC/patches/wine" ]; then
        for cand in "$SRC/wine-pogue-src" "$WORKSPACE_ROOT/wine-pogue-src" "$ROOT/wine-pogue-src"; do
            if [ -d "$cand/patches/wine" ]; then POGUE_SRC="$cand"; break; fi
        done
    fi
    if [ -z "$POGUE_SRC" ] || [ ! -d "$POGUE_SRC/patches/wine" ]; then
        POGUE_SRC="$WORK_DIR/wine-pogue-src"
        if [ ! -d "$POGUE_SRC/patches/wine" ]; then
            echo "== Fetching pinned wine-pogue patch archive =="
            rm -rf "$POGUE_SRC" "$POGUE_SRC.tmp"
            mkdir -p "$POGUE_SRC.tmp"
            POGUE_COMMIT=258ee82ad718322ea7d3311b32f29fd2fd3f9360
            curl -fsSL --retry 3 -o "$WORK_DIR/wine-pogue.tar.gz" \
                "https://github.com/geoffwoollams/wine-pogue/archive/${POGUE_COMMIT}.tar.gz"
            tar -xzf "$WORK_DIR/wine-pogue.tar.gz" --strip-components=1 -C "$POGUE_SRC.tmp"
            rm -f "$WORK_DIR/wine-pogue.tar.gz"
            mv "$POGUE_SRC.tmp" "$POGUE_SRC"
        fi
    fi

    POGUE_TREE="$WORK_DIR/pogue-tree"
    POGUE_BUILD="$WORK_DIR/pogue-build-i386"
    OVERLAY_HASH="$(
        {
            printf '%s\n' "258ee82ad718322ea7d3311b32f29fd2fd3f9360"
            (cd "$BACKPORT" && find patches/pogue files/pogue -type f -print0 2>/dev/null | sort -z | xargs -0 sha256sum)
        } | sha256sum | cut -d' ' -f1
    )"
    if [ ! -f "$POGUE_TREE/.overlay-hash" ] || [ "$(cat "$POGUE_TREE/.overlay-hash" 2>/dev/null || true)" != "$OVERLAY_HASH" ]; then
        bash "$BACKPORT/prepare-pogue-tree.sh" "$POGUE_TREE" "$POGUE_SRC" "$BACKPORT"
        printf '%s\n' "$OVERLAY_HASH" > "$POGUE_TREE/.overlay-hash"
    fi

    if in_list wpnapps "${SEL_POGUE[@]}"; then
        require_source_absent "$POGUE_TREE/dlls/wpnapps/Makefile.in" "UNIXLIB"
        require_source_absent "$POGUE_TREE/dlls/wpnapps/Makefile.in" "notify_unix.c"
        require_source "$POGUE_TREE/dlls/wpnapps/toast.c" "Desktop toast popups are not available"
    fi
    if in_list twinapi.appcore "${SEL_POGUE[@]}"; then
        require_source "$POGUE_TREE/dlls/twinapi.appcore/core_input_gen.c" "uwp_inject_touch_input"
    fi
    if in_list uwpweb "${SEL_POGUE[@]}"; then
        require_source_absent "$POGUE_TREE/dlls/uwpweb/Makefile.in" "pogueweb"
        require_source "$POGUE_TREE/dlls/uwpweb/engine.c" "web view not available"
    fi
    if in_list windows.web "${SEL_POGUE[@]}"; then
        require_source "$POGUE_TREE/dlls/windows.web/http.c" "static void content_free( void *context )"
        require_source "$POGUE_TREE/dlls/windows.web/http.c" "content_free, out"
        require_source_absent "$POGUE_TREE/dlls/windows.web/http.c" "(void (*)( void * ))content_Release"
    fi
    if in_list bcrypt "${SEL_POGUE[@]}"; then
        require_source_absent "$POGUE_TREE/dlls/bcrypt/Makefile.in" "UNIXLIB"
        require_source "$POGUE_TREE/dlls/bcrypt/bcrypt_main.c" "get_des_property"
    fi

    configure_wine_tree "$POGUE_TREE" "$POGUE_BUILD"

    for m in "${SEL_POGUE[@]}"; do
        case "$m" in
            wpnapps|twinapi.appcore|uwpweb|windows.web)
                if [ -d "$POGUE_BUILD/dlls/$m" ]; then
                    find "$POGUE_BUILD/dlls/$m" -type f \( -name '*.o' -o -name '*.a' -o -name '*.dll' \) -delete
                fi
                ;;
        esac
    done

    echo "== Building wine-pogue tree host tools and headers =="
    make -C "$POGUE_BUILD" -j"$JOBS" tools/all tools/widl/all tools/winebuild/all include/all

    # Build the uwpweb stub first so its import library exists for windows.ui.xaml.
    if in_list uwpweb "${SEL_POGUE[@]}"; then
        prepare_chmod "$POGUE_TREE" uwpweb
        build_module_targets "$POGUE_TREE" "$POGUE_BUILD" "dlls/uwpweb/i386-windows/uwpweb.dll"
    fi
    POGUE_TARGETS=()
    for m in "${SEL_POGUE[@]}"; do
        [ "$m" = uwpweb ] && continue
        prepare_chmod "$POGUE_TREE" "$m"
        POGUE_TARGETS+=("dlls/$m/i386-windows/$m.dll")
    done
    build_module_targets "$POGUE_TREE" "$POGUE_BUILD" "${POGUE_TARGETS[@]}"
    for m in "${SEL_POGUE[@]}"; do
        copy_stripped_dll "$POGUE_BUILD/dlls/$m/i386-windows/$m.dll" "$m"
    done
fi

if [ "$CCACHE_ENABLED" = 1 ]; then
    echo "== ccache stats after build =="
    ccache -s 2>/dev/null || true
fi
echo "== done: i386 PE outputs ready in $DIST_PE =="
