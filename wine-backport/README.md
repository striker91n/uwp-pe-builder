# Wine i386 PE UWP backport overlay

This directory contains the source patches and small replacement files used by
`tools/uwp/build-pe-linux.sh` to produce the i386 PE DLLs for the UWP PE
backport on top of EmuPC 2.1.4's Wine 11.4 fork.

It contains no game files, no Microsoft runtime files (VCLibs/VCRuntime/Wine
Mono), no IPAs, no signing material, no saves, no logs and no personal data.

## Provenance / attribution

- EmuPC source baseline: tag `v2.1.4`, commit
  `0b4dee928be21bcaa24271eb3e5b18f96c3a7b7c` (Wine 11.4 iOS/ARM fork).
- wine-pogue patches: commit
  `258ee82ad718322ea7d3311b32f29fd2fd3f9360`
  (<https://github.com/geoffwoollams/wine-pogue>), applied to upstream
  `wine-12.0-rc3.tar.xz`
  (`https://dl.winehq.org/wine/source/12.0/wine-12.0-rc3.tar.xz`, SHA-256
  `99e8c611ad69ceeabc62862d9bea4b11e8b81d8e3c3f9dcdf503311dfd3b60e5`).
- Wine-pogue code and portions derived from it are LGPL-3.0-or-later. The
  required attribution — **Based on wine-pogue by Geoff Woollams,
  https://github.com/geoffwoollams/wine-pogue** — is kept in the repository
  `NOTICE`, in `tools/uwp/wine-pogue-NOTICE.txt`, and in the headers of the
  adapted source files. The combined Wine work is distributed under
  LGPL-3.0-or-later. Full licence texts are in the repository `licenses/`.

## Build recipe

Run on `ubuntu-24.04` after `tools/uwp/prepare-source.sh`:

```sh
cd src
bash tools/uwp/build-pe-linux.sh                 # all whitelisted modules
bash tools/uwp/build-pe-linux.sh windows.ui.xaml # optional subset (space separated)
```

Environment:
- `EMUPC_SRC` — prepared EmuPC source root (default auto-detected: `$ROOT`,
  where `$ROOT` is `src/` in the CI checkout).
- `WINE_POGUE_SRC` — extracted wine-pogue repository (default auto-detected
  next to `src/`, or downloaded into `.uwp-work/` if absent).
- `PE_OUT` — main output dir (default `<workspace>/dist/pe/i386-windows`).
  DLLs are also copied to `<workspace>/dist/uwp-i386/` and
  `src/app/Madeira/i386-windows/` for the workflow's `collect-changed.py`.
- `JOBS`, `WORK_DIR` (default `src/.uwp-work`), `LLVM_MINGW_DIR`.
- `CCACHE_DIR`, `CCACHE_MAXSIZE` (default `2G`), `CCACHE_BASEDIR` (default
  source root), `ALLOW_NO_CCACHE=1` (not for CI).
- Host packages: `bison flex make gcc g++ perl python3 pkg-config curl
  xz-utils zip unzip ca-certificates git ccache`.

The LLVM-MinGW toolchain is expected under
`toolchains/llvm-mingw-20260421-ucrt-ubuntu-22.04-x86_64` (installed by
`prepare-source.sh`).

### ccache

`build-pe-linux.sh` requires `ccache` (unless `ALLOW_NO_CCACHE=1`). When
`ccache` is on `PATH` it creates wrappers in `$WORK_DIR/ccache-bin` for
`i686-w64-mingw32-gcc`, `-g++`, `-clang`, `-clang++`, `-c++`, `-cc` that
`exec ccache <real-tool> "$@"`, prepends that directory to `PATH` before the
Wine configure/make steps, and exports:

```
CCACHE_DIR          (default $WORK_DIR/ccache)
CCACHE_MAXSIZE      (default 2G)
CCACHE_COMPILERCHECK=content
CCACHE_BASEDIR      (default source root / $PWD)
CCACHE_NOHASHDIR=1
```

It prints `ccache -s` before and after the builds. Cache
`src/.uwp-work/ccache` (or `CCACHE_DIR`) and, optionally, the configured trees
`src/wine/build-i386` and `src/.uwp-work/pogue-build-i386` in CI. Because the
EmuPC build tree is in place under `src/wine/build-i386`, it matches the
workflow's existing Wine tree cache path.

## Strategy and explicit deviation from "11.4 headers only"

Two build trees are used, never mixing PE/unix versions inside one binary:

1. **EmuPC 2.1.4 Wine 11.4 fork tree** (`src/wine`, patched in place by
   `patches/emupc/*.patch`, built in `src/wine/build-i386`) for the modules
   whose EmuPC fork or existing unixlib matters:
   - `combase` — package class lookup/registration from `AppxManifest.xml`,
     package namespace fallback, `RoUnregisterForApartmentShutdown`,
     `RoFailFastWithErrorContext` implemented (logs and calls
     `RaiseFailFastException` instead of the old unimplemented stub),
     `__wine_set_application_sta` stub export, `ApiInformation` routing to
     `twinapi.appcore`; EmuPC's implicit-MTA and SCM-retry changes are
     preserved; `CoGetPSClsid` calls `register_current_package()`. Manifest
     `CLRHost.dll` maps to `C:\windows\system32\wpnapps.dll` and
     `Microsoft.Xbox.dll` maps to `C:\windows\system32\microsoft.xbox.dll`.
   - `kernelbase` — package identity parsed from `AppxManifest.xml` next to
     the exe (walking up to 8 parent dirs), real SHA-256/base32 publisher id
     (`GAMELOFTSA.Asphalt8AirborneGoldEdition_0pp20fcewvvtj` for the target
     manifest), `GetCurrentPackageFullName/FamilyName/Id/Info/Path`,
     `GetCurrentApplicationUserModelId`, current-process
     `GetPackageFullName/GetPackageFamilyName/GetPackagePathByFullName`.
     EmuPC's iOS version-reporting fix in `version.c` is preserved. Adds the
     missing constants/prototypes to `include/appmodel.h`.
   - `shcore` — pogue `0397` `CreateStreamOverRandomAccessStream` /
     `rastream.c` implementation (EmuPC 11.4 had stub exports; UWP modules
     call it).
   - `msxml3` — pogue `0003` offline `IXMLHTTPRequest2`
     (`FreeThreadedXMLHTTP60`); original proxy-stub-free offline patch.
   - `xaudio2_8` — EmuPC 11.4 FAudio `CoInitializeEx(COINIT_MULTITHREADED)`
     (pogue `1064`) so the game thread is not made STA.
2. **wine-pogue tree** (Wine 12.0-rc3 + all 1228 wine-pogue patches + this
   overlay's `patches/pogue` and `files/pogue`) under `src/.uwp-work/` for the
   pure-PE UWP modules, built with the same
   `--enable-archs=i386 --without-x --without-vulkan --without-freetype
   --without-gnutls --disable-tests --enable-winegstreamer` flags:
   - `twinapi.appcore`, `windows.ui.xaml`, `windows.ui`,
     `windows.storage.applicationdata`, `windows.storage`,
     `windows.applicationmodel`, `windows.web`, `wpnapps`, `wintypes`,
     `cryptowinrt`, `microsoft.xbox`, `geolocation`, `threadpoolwinrt`,
     `windows.system.profile.systemid`,
     `windows.security.authentication.onlineid`,
     `windows.security.credentials.ui.userconsentverifier`,
     `windows.ui.core.textinput`, `windows.devices.enumeration`,
     `windows.globalization`, `windows.graphics`, `windows.networking`,
     `windows.networking.connectivity`, `windows.networking.hostname`,
     `windows.media`, `windows.media.devices`, `windows.media.mediacontrol`,
     `windows.media.playback.mediaplayer`, `uwpweb`, `bcrypt`.

**Deviation to document explicitly: `bcrypt` is built from the wine-pogue
tree, not the EmuPC 11.4 tree.** EmuPC 11.4's `bcrypt_main.c` is TomCrypt +
GnuTLS-unixlib-based and supports only 3DES, not DES; the target game's
PasswordVault encryption uses a 32-byte DES key and needs
`BCRYPT_DES_ALGORITHM` plus DES key truncation (pogue `1075`). The pogue/Wine
12 sources include a pure-PE SymCrypt `bcrypt` with DES support (bundled
`libs/symcrypt`), no UNIXLIB and no new unixlib ABI. Shipping that i386 PE
`bcrypt.dll` replaces the i386 crypto backend without touching the app's
static unixlibs. EmuPC's `bcrypt/gnutls.c` unixlib is left untouched for any
other consumer, and the 64-bit farms are unchanged.

### `wpnapps` without UNIXLIB

Pogue's `wpnapps.dll` normally carries `UNIXLIB = wpnapps.so` for D-Bus
desktop toast popups. This overlay removes the unixlib and replaces
`toast_show_desktop`/`toast_hide_desktop`/`toast_remove_desktop` with no-op
stubs (`patches/pogue/0001-wpnapps-no-unixlib.patch`). PasswordVault,
notifications objects/history, sensors, Facebook/Vungle managed-component
stand-ins and the rest of `wpnapps` are unchanged.

### Wine 12-only exports avoided

Two exports in the wine-pogue PE sources do not exist in EmuPC's Wine 11.4
DLLs and are handled without changing any 11.4 unix side:
- `twinapi.appcore/core_input_gen.c` calls `user32!InjectTouchInput`
  (Wine 12 export; EmuPC 11.4 has it commented out as a stub). The optional
  synthetic pinch/touch-stick injection is unused by this game and is
  replaced with a local failing stub
  (`patches/pogue/0002-twinapi-no-user32-injecttouchinput.patch`).
- `twinapi.appcore` calls `combase!__wine_set_application_sta`. EmuPC 11.4's
  combase has no application-STA support; the emupc combase patch adds the
  export as a no-op stub so the PE import resolves and the UI thread behaves
  as a normal STA.
`ClipCursor` (user32) and `GetTickCount` (kernel32) already exist in EmuPC
11.4. Other cross-module helpers (`__wine_xbl_*`, `CreateDirect3D11*`,
`__wine_core_*`, storage/media internal helpers) are resolved dynamically or
between DLLs built together from the pogue tree.

### `windows.web` async content release calling convention

Pogue's `dlls/windows.web/http.c` passes `content_Release` (a COM method,
`WINAPI`/stdcall, `ret 4`) as `async_start`'s free-context callback, whose type
is a plain C cdecl function pointer. When an `HttpStringContent`-backed async
operation is released, `async_Release` calls it and then also adds `esp,4`;
the stack ends up 4 bytes high and the epilogue pops a return address as EBP
and the operation pointer as EIP, crashing on execute access to the freed
operation object (observed in candidate 1002 as `page fault ... 1DCCCDD0`,
thread 0054, `windows.web.dll+0x119fb`/`+0x10d6e`). The first request without
a body did not hit it; the news POST with `HttpStringContent` did.
`patches/pogue/0003-windows.web-content-release-convention.patch` adds a
cdecl `content_free` wrapper (`TRACE("freeing content %p.\n", context)`) that
calls `content_Release`, and passes the wrapper to `async_start`.

### `uwpweb` stub

Pogue's `uwpweb.dll` normally imports `pogueweb.dll` and talks to an Electron
sidecar (not possible on iOS). This overlay replaces
`dlls/uwpweb/engine.c` and its `Makefile.in`
(`files/pogue/dlls/uwpweb/`) with a stub exporting every symbol in
`uwpweb.spec`, implementing `uwpweb_create/create_ex` as `NULL` and all
operations as no-ops/failures. WebView objects remain registered and do not
crash; they show no page.

### `windows.storage` / `uwp-storage`

There is no GE-Proton `windows.storage` on EmuPC/iOS. The pogue
`windows.storage.dll` is built normally as `i386-windows/windows.storage.dll`
and registered by the rebuilt DLL; no separate `uwp-storage.dll` is produced.
The pogue runner's `uwp-storage.dll` workaround is not needed.

## Outputs

`build-pe-linux.sh` strips each DLL with
`i686-w64-mingw32-strip --strip-debug` and copies it to:
- `src/app/Madeira/i386-windows/` (read by the workflow collector),
- `<workspace>/dist/uwp-i386/` (read by the workflow collector),
- `<workspace>/dist/pe/i386-windows/` (recipe output).

It does not copy DXMT DLLs (`dxgi.dll`, `d3d11.dll`, `d3d10core.dll`,
`d3d9*`, `winemetal.dll`), `dwrite.dll`, `ntdll.dll`, `win32u.dll`,
`ws2_32.dll`, `winhttp.dll`, `secur32.dll`, `crypt32.dll`,
`bcryptprimitives.dll`, `mfplat.dll`, `mfreadwrite.dll` or
`winegstreamer.dll`; those stay from the EmuPC 2.1.4 base IPA.

### Patch-application and compiled-marker verification

Patch application uses a strict reverse dry-run without GNU patch `--batch`
(a batch reverse dry-run ignores `-R` and reports success on a pristine tree).
`build-pe-linux.sh` then checks source markers for every overlay patch, deletes
compiled objects of patched EmuPC modules (and the FAudio objects linked into
`xaudio2_8`) so cached build trees cannot reuse unpatched objects, and checks
compiled DLL markers after the build: `combase` (`AppxManifest.xml`,
`InProcessServer`, package registry path, `microsoft.xbox.dll`, `wpnapps.dll`,
`fail-fast`), `kernelbase` (`AppxManifest.xml`, `package manifest in %s.`),
`xaudio2_8` (`XAudio2: COM multi-threaded apartment`), `msxml3` (offline
`httprequest2` message), `shcore` (`rastream` trace), `wpnapps` (no
`__wine_init_unix_call`), `twinapi.appcore` (no `InjectTouchInput` import),
`uwpweb` (stub message), `windows.web` (`freeing content %p.` cdecl wrapper
marker) and `bcrypt` (SymCrypt DES path). Any missing marker fails the build
before artifacts are collected.

## Known compile/CI risks

- pogue modules built on the Wine 12 tree may import a Wine 12 export absent
  from EmuPC 11.4's i386 kernelbase/combase/ntdll; `verify_pe.py` import
  closure names any missing symbol. No new unixlib call is expected
  (wpnapps' unixlib is removed; bcrypt is SymCrypt/no unixlib).
- `windows.ui.xaml` may require a declaration added to a shared 11.4 header
  for its own compilation only; the UWP modules are compiled in the pogue
  tree with Wine 12 headers, so this is limited to pogue-tree configure/make
  dependencies and any import closure gaps in the EmuPC tree.
- `microsoft.xbox`, `mediaplayer`, `windows.networking` and `windows.web`
  import libs require the pogue tree's own `uuid`/`mfplat`/`mfreadwrite`
  import libraries; make may build those import libraries as dependencies
  without copying the corresponding DLLs.
