# overlay/dxmt-patches

Patch set applied on top of EmuPC 2.1.4's `dxmt/` source (which already carries
EmuPC's own `build/dxmt-patches/0001..0008`). Only PE-side sources change; no
native DXMT unix library (`libdxmt_combined.a`), ntdll or win32u rebuild is
needed.

| Patch | Files | What it does |
|---|---|---|
| `0009-dxgi-swapchain-for-corewindow-composition.patch` | `src/dxgi/dxgi_factory.cpp` | `MTLDXGIFactory::CreateSwapChainForCoreWindow` queries the CoreWindow for `ICoreWindowInterop` `{45D64A29-A63E-4CB6-B498-5781D298CB4F}`, calls `get_WindowHandle` and forwards to the existing `CreateSwapChainForHwnd`. `CreateSwapChainForComposition` finds this process's `WineCoreWindow` top-level HWND (default target) and forwards there; `env.MADEIRA_DXGI_COMPOSITION_TARGET=panel` selects the `WineUwpSwapChainPanel` child window instead when present. Logs `[corewindow]` / `[composition]` desc lines (`how=`, `hwnd=`, `asked=WxH`, format, buffers, effect, scaling, alpha, usage, flags). |
| `0010-d3d11-swapchain-matrix-transform.patch` | `src/d3d11/d3d11_swapchain.cpp` | `IDXGISwapChain2::SetMatrixTransform` / `GetMatrixTransform` store and return a scale+offset matrix (`S_OK`) instead of `DXGI_ERROR_INVALID_CALL`; logs `[swap-diag] SetMatrixTransform scale=… offset=…`. Needed by XAML `SwapChainPanel` / ANGLE callers. |
| `0011-dxgi-inproc-mod-loader.patch` | `src/dxgi/dxgi_factory.cpp` | Once per process, from `CreateDXGIFactory2` (called by `CreateDXGIFactory` and `CreateDXGIFactory1` too), reads `env.MADEIRA_INPROC_DLL`: a DLL file name (resolved against the main executable's directory) or absolute path; rejects `..` components; `LoadLibraryW`, logs `[inproc] loaded <name> module=…`, calls the exported `A8ModMenuStart` if present and never `FreeLibrary`s. Never runs in `DllMain`. No `WINEDLLOVERRIDES` entry is needed for the mod DLL. |

## Applying

```sh
overlay/dxmt-patches/apply.sh [--revert] [DXMT_DIR]
```

`DXMT_DIR` defaults to `$EMUPC_DIR/dxmt` or `<overlay>/../EmuPC/dxmt`. The
script is idempotent (stamp file `.overlay-dxmt-patches` in the dxmt tree) and
reverts in reverse order. Build with `overlay/tools/uwp/build-dxmt.sh` on a
macOS runner; it rebuilds the i386 `dxgi.dll` and `d3d11.dll` targets and
copies stripped copies to `OUT_DIR`.

## Build impact (i386 farm only; arm64ec/aarch64 skipped in the first cut)

- `dxgi.dll`: `src/dxgi/dxgi.dll` (factory changes + in-process loader).
  i386 DXMT already links `user32` through `wsi_window_win32.cpp`.
- `d3d11.dll`: `src/d3d11/d3d11.dll` (the swapchain class lives there).
- No `d3d10core.dll`, `d3d9*`, `winemetal.dll` or unix-side changes.
