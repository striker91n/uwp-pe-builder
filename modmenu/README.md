# overlay/modmenu

In-process Asphalt 8 mod menu (`Asphalt8ModMenu.dll`, PE32 i386) for EmuPC's
WoW64 farm. Built from the existing 32-bit trainer source; the patch tables,
offsets, original-byte verification and the 19 toggles are unchanged.

## How it runs

- Loaded into `Asphalt8.exe` by the patched i386 DXMT `dxgi.dll` from
  `CreateDXGIFactory2` (once), reading `env.MADEIRA_INPROC_DLL` (file name in
  the game directory, or an absolute path; `..` rejected). The loader calls the
  exported `A8ModMenuStart`; no `WINEDLLOVERRIDES` entry is needed for this
  DLL and the loader never frees it. Nothing runs in `DllMain` beyond saving
  `hInst`.
- `A8MOD_INPROC` code path: the game is already running, so there is no
  `OpenProcess`, `ReadProcessMemory`, `WriteProcessMemory`, `VirtualAllocEx`,
  `CreateToolhelp32Snapshot`, `FindGamePid` or helper process. Base is
  `GetModuleHandleW(NULL)`; patches use local `memcpy`, `VirtualProtect`,
  `FlushInstructionCache`; code caves are allocated with `VirtualAlloc` inside
  rel32 reach (±2 GB) of the hook site and freed with `VirtualFree`.
- Attach verifies the 4.4.0j build signature at RVA `0x1AEC56` before any
  patch. A different build logs "build signature does not match" and disables
  patching.
- `F5` (in-process): restore every patch, verify the original bytes, reset all
  toggles and stay attached. `Exit` / `WM_DESTROY`: restore every patch, log
  `Exit: patches restored=ok|FAIL`, close the overlay; the game keeps running.
  Process exit needs no restore (memory only; no game file is modified).
- `A8MOD_SELFTEST=1` runs the existing self-test on the overlay thread after
  attach: every toggle on → state on → off → original bytes restored, then all
  compatible toggles at once for 2.5 s, `game_alive=yes`, restore-all check and
  a final `SELFTEST: PASS|FAIL (N failures)` / `SELFTEST RESULT:` line. Use a
  disposable LocalState copy: Credits/Career Finish may be written by the game
  while active.

## Overlay on iPad (EmuPC game mode)

- `840x640` top-level `WS_POPUP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW` GDI window
  (opaque, no color key, not monitor-sized) plus a `96x48` always-visible
  draggable `MOD` pill when collapsed. Tap the pill to expand; drag it to move;
  the panel's title bar drags; `X` collapses to the pill. Both positions are
  clamped to the 1152×800 virtual desktop and saved.
- Drawn by EmuPC's game-mode compositor (top-level, non-Metal, does not cover
  the desktop). No D3D swapchain, no X11 helper, no subprocess.
- Touch: with `env.MADEIRA_TOUCH_MOUSE=1` for the game, direct touches become
  absolute mouse clicks hit-tested to the topmost top-level window (the panel);
  taps outside it go to the game. The "Touch" pointer mode or a hardware mouse
  also work.
- Keys: best-effort `WH_KEYBOARD_LL` + `RegisterHotKey(VK_INSERT)` plus a 400 ms
  `GetAsyncKeyState(VK_INSERT)` poll (hook/hotkey sources latch so one press
  toggles once) and focused `WM_KEYDOWN`/`WM_CHAR` for `Esc`, `F5` and the
  credits digits. On collapse focus returns to this process's `WineCoreWindow`.
- Log and ini live under `%APPDATA%\Asphalt8ModMenu\` (fallback `%TEMP%`),
  never in the game directory. Log lines: `Asphalt8ModMenu start (inproc=1 …)`,
  `Attached pid=… base=0x… (in-process)`, `ON/OFF inject|direct …`,
  `RESTORE CHECK failed …`, `F5 reset: restored=ok|FAIL`,
  `Exit: patches restored=ok|FAIL`, `SELFTEST …`.

## Environment

| Variable | Effect |
|---|---|
| `A8MOD_START=panel` | start with the 840×640 panel open instead of the pill |
| `A8MOD_SELFTEST=1` | run the automated toggle/restore self-test after attach |
| `MADEIRA_INPROC_DLL=Asphalt8ModMenu.dll` | DXMT loader: load this DLL from the game directory |

## Build

```sh
tools/uwp/build-modmenu.sh
```

Uses `i686-w64-mingw32-clang++ -O2 -std=c++17 -shared -static-libgcc
-static-libstdc++ -DUNICODE -D_UNICODE -DA8MOD_INPROC -Wl,--kill-at` with
`-luser32 -lgdi32 -lshell32 -lcomctl32`, strips debug info, writes
`Asphalt8ModMenu.dll` and `SHA256SUMS` to `OUT_DIR` (default
`overlay/build/modmenu`). ccache is used when available (`CCACHE_DIR`,
`CCACHE_MAXSIZE`, `CCACHE_COMPILERCHECK=content`, `CCACHE_BASEDIR`,
`CCACHE_SLOPPINESS`; `ccache -s` printed). The built DLL imports only
`USER32`, `GDI32`, `KERNEL32` and UCRT api-sets; it exports `A8ModMenuStart`.
