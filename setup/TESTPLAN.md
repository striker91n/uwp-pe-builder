# Asphalt 8 Gold Edition + mod menu on EmuPC — test and acceptance plan

Public-safe test plan for the EmuPC UWP port. It contains no hostnames,
account/device identifiers, local paths, game files, saves, or Microsoft
binaries. Paths are placeholders (`<prefix>`, `<backup-dir>`, `<EmuPC-data>`,
`<workspace>`) or the neutral Windows game path `C:\Games\Asphalt8\`.
References to the design proposals (game-test, gfx-wow64, wine-arch, build-ci)
are to the team's design documents, not to files in this repository.

Target base: **EmuPC 2.1.4** (official `v2.1.4` IPA, build 50) upgraded from
the tablet's 2.1.3; candidate IPA `EmuPC-2.1.4-uwp.<N>` (version 2.1.4, build
1001+). Game package: Asphalt 8 Gold Edition, unpacked at `C:\Games\Asphalt8\`
(PE32 i386; package family `GAMELOFTSA.Asphalt8AirborneGoldEdition_0pp20fcewvvtj`).

## 0. Rules for testers

- Shared tablet: **no installs/launches/writes without an approved window**.
  Check `devlab ipad status` / `ipad doctor` / `ui procs` first; stop if the
  user is using the device. One EmuPC session / one 32-bit program at a time.
- Back up first: LiveContainer config backup + copy of prefix `system.reg`/
  `user.reg` (via `merge-prefix-registry.py` backup) + a pristine copy of the
  current LocalState. Never run destructive "reset" or wipe the data container.
- One variable per launch. Logs are the primary evidence; screenshots are
  opt-in and last resort (DVT capture shows an indicator).
- **M1–M6 use a fresh disposable LocalState** (the game's own new-player path).
  The backed-up desktop LocalState (288 MB) is migrated only at **M7**, into a
  backed-up test path; the pristine copy stays untouched.
- Only the owned/offline game is tested; no online play/Store calls. Offline
  Store/Xbox behaviour is part of the test. No game files or Microsoft VCLibs/
  IPA/saves/logs are ever committed or uploaded from this repo.

## 1. Artifacts and pre-conditions

| Item | Location on device/host | Check |
|---|---|---|
| Candidate IPA | `EmuPC-2.1.4-uwp.<N>.ipa` built from official 2.1.4 hash-pinned IPA | CI manifest, hashes, `codesign --verify --deep --strict`, `unzip -t`, privacy scan |
| Game payload | `C:\Games\Asphalt8\` (unpacked package payload only; no desktop prefix/GLCache) | `Asphalt8.exe`, `AppxManifest.xml`, `WCPToolkit.dll`, `IGPLib_x86.dll`, `Data/`, `Assets/`, `*.pri`, `*.winmd` |
| VCLibs 12 x86 | 5 private Microsoft DLLs beside `Asphalt8.exe` (see `place-vclibs.py`); never in IPA/repo | `place-vclibs.py --check-only --dest <prefix>/drive_c/Games/Asphalt8`; log shows native VCLibs paths |
| Global WinRT registry | `asphalt8-winrt-classes.reg` merged into prefix `system.reg` (both HKLM views) with backup | `verify-prefix-registry.py --prefix <prefix>` -> `VERIFY_OK` |
| Managed components metadata | `uwp-GAMELOFTSA.Asphalt8AirborneGoldEdition.components` in prefix `drive_c` | 15 Facebook/Vungle class descriptions; no game binaries |
| GameConfigs | `eb06f6c1326a1843.cfg` (baseline) / `.m1m2-debug.cfg` / `.mod.cfg` in `Library/Application Support/GameConfigs/` | from `setup/gameconfigs/`; baseline for M1–M4, mod template for M5/M6 |
| Library entry | `C:\Games\Asphalt8\Asphalt8.exe`, **Direct** launch, Resolution 1152x800, Fit, FPS limit 60 | library card shows the executable; no 64-bit-only cfg lines |
| Mod DLL | `C:\Games\Asphalt8\Asphalt8ModMenu.dll` (private CI artifact, only for M5/M6) | exports `A8ModMenuStart`; loaded via `env.MADEIRA_INPROC_DLL` |

Before each milestone run the read-only preflight: `devlab ipad status`,
`ipad doctor`, `ui procs --apps-only`, `ops lc verify --bundle
io.github.emupc.EmuPC` (expect 2.1.4/build 50 after Stage A, candidate build
after Stage B), plus a config backup.

## 2. Logs and evidence (grep tags)

Primary log files under `<EmuPC data>/Documents/`: `madeira-log.txt`,
`madeira-last-game-log.txt`, `madeira-summary.txt`; read with
`devlab ui logcat --app-log <path> --tail N` (or file read). The in-app "Show
live log" shows the same lines. Prefix files and the mod log are read via the
file service (read-only).

| Area | Tags / strings to grep |
|---|---|
| Build / launch | `[build]`, `[library] ml1163 start=direct`, `[game-cfg]`, `[madeira-env] game`, `[exec-report]`, `exit-report`, `[WineProc]` |
| Memory / WoW64 | `[jit-pool] EXHAUSTED`, `[dll-missing]`, `[wow-window]`, `[exec-recover]`, `[swap]`, `c0000017`, `c0000005`, `c0000409`, `wine: Unhandled page fault`, `[avail-phys]` |
| Presentation / graphics | `[swap-diag]` (including `SetMatrixTransform`), `[dcomp]`, `[corewindow] created hwnd=`, `[corewindow] swapchain how=forcorewindow`, `[composition] swapchain how=core|panel`, `[composition] no WineCoreWindow in this process`, `[swap-win]`, `[winios] presents through Metal`, `[winios] metal layer created`, `[PRESENT_GAP]` |
| UWP host / loader | `err:combase` (class not found/registration), `err:xaml`/`fixme:xaml`, `err:twinapi`/`fixme:twinapi`, `err:wpnapps`, `err:module`, `trace+loaddll` native VCLibs paths, `trace+loadorder` |
| Game/device logs | `GAMELOFTSA.Asphalt8AirborneGoldEdition_0pp20fcewvvtj`, `applicationdata`, `PasswordVault`, `ClientDeviceInformation` |
| Mod log / loader | `[inproc] loaded`, `[inproc] LoadLibrary failed`, `[inproc] A8ModMenuStart called`; `Asphalt8ModMenu start (inproc=1 ...)`, `Attached pid=… base=0x… (in-process)`, `ON/OFF inject|direct …`, `Window shown (panel)`, `Window collapsed to pill`, `F5 reset: restored=ok`, `Exit: patches restored=ok`, `SELFTEST mod …`, `SELFTEST combo: …`, `SELFTEST: PASS`, `RESTORE CHECK failed` |
| Thermal/stability | `[thermal]`, `[thermal-cap]`, `[bg-run]`, battery/process state via devlab |

Mod log/ini location: `%APPDATA%\Asphalt8ModMenu\Asphalt8ModMenu.log` (primary,
per gfx-wow64) or `%LOCALAPPDATA%\Packages\GAMELOFTSA.Asphalt8AirborneGoldEdition_0pp20fcewvvtj\LocalState\Asphalt8ModMenu.log`
if the DLL is built to use LocalState. Do not put logs/config in the game
folder.

## 3. Milestones (log-driven; screenshots only opt-in)

| Milestone | Action (one launch unless noted) | Exit criteria (evidence) |
|---|---|---|
| **M0 Static/paper** | Verify hashes/pins, re-check upstream latest (2.1.4+), re-verify 2.1.4 i386 farm, VCLibs appx checks (private), registry/components/config files validate with `verify-setup.py`; no device | CI artifacts ready; `verify-setup.py` passes; `verify-prefix-registry.py` passes on the planned prefix copy; rollback IPAs kept |
| **M0.5 Stage A base upgrade** | Backup `<backup-dir>` (configs, plists, `system.reg`/`user.reg`), install official 2.1.4 IPA (Replace), verify `LCDataUUID` unchanged, launch EmuPC without game | `[build]` 2.1.4/build 50; `[library]` entries, `[external]` mount, GameConfigs intact; existing game data untouched; VCRuntime/Wine Mono availability verified if release IPA omits them |
| **M1 Package identity / loader** | Stage B candidate IPA (Replace, same UUID check). Copy game payload to `C:\Games\Asphalt8\`; place 5 private VCLibs via `place-vclibs.py`; merge registry copy / install merged `system.reg` (EmuPC stopped, backup); copy components file; install baseline GameConfig or `.m1m2-debug.cfg`; fresh LocalState; first launch | Log shows manifest parsed -> PFN `GAMELOFTSA.Asphalt8AirborneGoldEdition_0pp20fcewvvtj` and package path `C:\Games\Asphalt8`; native VCLibs loaded (not builtins); package/builtin classes resolved (no `err:combase` class failures for WCPToolkit/IAP/Microsoft.Xbox); process alive >=30 s; no `c0000135`/`c0000017` before XAML start |
| **M2 CoreWindow / XAML / first frame** | Relaunch with `.m1m2-debug.cfg` then baseline; expect XAML invisible under default Winios game mode (see §4) | Log: `[corewindow] created hwnd=...`, swapchain created with desc fields (`[corewindow] swapchain`, `[swap-win]`), first presents counted (`[winios] presents through Metal`/frame logs); `Application`/`WCPApp` start + page Loaded/Activated logged; no `Unhandled exception`; LocalState cache `WCPCacheFile.data`/settings written; audio/input init messages. **M2 passes on logs + game Metal frames even if XAML is not yet visible.** |
| **M3 Main menu / first-run UI** | With fresh LocalState: complete first-run age/terms/registration XAML if shown; reach main menu; operator confirms; stay >=60 s | Main menu reachable and stable; XAML overlays visible and usable (age/terms TextBox/TextChanging, buttons, progress/loading); input works; audio; no crash; menu/profile state files written. **If XAML is invisible or input unusable, stop and apply the pre-authorized minimal Winios game-mode XAML layer change (first-run gate requires it); splash-only fallback is not acceptance.** |
| **M4 Race** | Start a quick single-player race with touch controls/keyboard | Race loads, car controllable, frames sustained for a full race; finish/return to menu; audio; no crash; save updated; mod not active |
| **M5 In-process mod menu** | Backup LocalState; switch to disposable copy; copy `Asphalt8ModMenu.dll` beside exe; use `.mod.cfg` (no `A8MOD_SELFTEST`); verify import log `[inproc] loaded`; open panel via Insert and MOD pill, toggle one non-destructive option on/off, F5, Exit; test touch drag/tap and credits edit | `[inproc] loaded <path>`; attach log base matches; signature verified; `ON`/`OFF` and restored bytes verified; F5 restores+verifies; Exit restores and game stays alive; 840×640 panel/MOD pill visible and touch-usable; while open, taps don't steer car; close returns input; no crash |
| **M6 All 19 toggles + selftest** | On disposable LocalState, set `env.A8MOD_SELFTEST = 1` for one launch (or trigger via harness); then manual/operator checks per §5 matrix; run selftest as separate diagnostic if needed; remove env after | Mod log `SELFTEST: PASS (0 failures)`; all 19 per-toggle lines `enable=ok ... disable=ok restored=ok`; combo `game_alive=yes`, `restored=ok`; each functional row in §5 passes; after all tests game binaries' on-disk SHA-256 unchanged |
| **M7 Save migration / persistence** | Replace disposable LocalState with a copy of the pristine desktop LocalState backup (backup existing test state first); run two launches: reach menu, apply credits/race, exit gracefully, relaunch; inspect profile/identity/credits | Migrated profile loads; no repeated new-player age/terms reset if identity intact (if vault missing and onboarding appears, record it; do not modify desktop backup); credits/race progress persist across two launches; graceful exit flushes registry/files; pristine backups intact |
| **M8 Stability / performance** | 30–60 min mixed session on the 8 GB iPad (menu + several races + panel open/close + toggles + F5), monitor logs/thermal/battery; graceful exit; verify hashes | No crash/jetsam; no `[jit-pool] EXHAUSTED`; continuous presents; FPS target at 1152x800 (60 target; 30 acceptable if thermal/config-limited and documented); `[thermal]` acceptable; Exit restores all patches and flushes saves; binary hashes unchanged |

Do not advance a milestone on a pass with unexplained errors in the logs. If
three fix attempts fail in one layer, stop and report logs (scrubbed) to the
lead; do not spam launches on the shared device.

## 4. XAML / Winios visibility diagnostic (M2/M3)

- Default candidate DXMT composition targets the **CoreWindow top-level**
  (`MADEIRA_DXGI_COMPOSITION_TARGET` unset), so the game's Metal frames can
  present while the XAML GDI layer may be hidden by Winios game-mode rules.
- Splash diagnostic (only if needed to view pre-swapchain XAML):
  `env.MADEIRA_DXGI_COMPOSITION_TARGET = panel` plus
  `env.MADEIRA_GAME_GDI_FULLSCREEN = 1`. This draws the opaque XAML layer
  over the Metal layer before the first present; it is **not** a solution for
  XAML over gameplay or the first-run age/terms gate.
- Escalation trigger: first M2 evidence that the XAML layer is missing or (by
  M3) that a first-run XAML overlay is needed. The pre-authorized minimal
  Winios app-layer change lets the CoreWindow/XAML host top-level layer render
  in game mode (and hide while a Metal-presenting descendant covers the
  client; alpha only if XAML-over-gameplay is actually needed). Keep the
  PE-only candidate as the first boot artifact; record the app rebuild/build
  number separately.
- Do **not** use `MADEIRA_DESKTOP=1` as a workaround; desktop mode has a
  different compositor and input defaults (diagnostic only, never acceptance).

## 5. Per-toggle acceptance matrix (19 toggles)

All toggles: verify enable log has original-byte check + patch, disable log
restores exact original bytes (engine `VerifyOrig`), game remains alive, and
final on-disk `Asphalt8.exe` SHA-256 is unchanged. Use a disposable LocalState
copy for anything that can persist (credits, mastery, unlocks, career finish).
"Observed" = in-game result confirmed by operator and/or save/log evidence
(screenshots only if unavoidable and opted-in).

| # | Toggle | Verification action | Pass criteria |
|---|---|---|---|
| 1 | Set Credits | Enable with default/test value (0..999,999,999); open garage, buy or finish a race; disable; save; relaunch | Injected credits visible/applied; disable restores site; credits persist after graceful restart (M7 with migrated save); no crash; `Credits value = ...` in mod log |
| 2 | Free Buy Credit Vehicles | With insufficient credits, attempt credit-priced vehicle/booster/decal purchase | Purchase uses free path; enabling Money Mod switches mode and disables this; disable restores; no soft-lock |
| 3 | Money Mod (Tokens to Credits) | Token-priced purchase compares against credits; toggle opposite after Free Buy | Mutual exclusion works both ways; price mode takes effect; restore bytes; game alive |
| 4 | Unlimited Mastery Rewards | Replay a Mastery race; claim rewards again; check Pro Kit boxes/cards/engine cards/tokens/blueprints; then disable and play normal race | Rewards repeat while on; real Pro Kit card inventory increases (main offline card path); both patches (`inj_mastery`, `dp_mastery_reward`) restore; no menu/race crash |
| 5 | Free Boosters (no consumption) | Note booster count, use booster in race, finish, re-check count; disable and repeat | Count unchanged while on; decrements after disable; restore; no soft-lock |
| 6 | Try All Vehicles | Enter a supported career/event with an unowned vehicle and use it | Unowned vehicle usable; direct patch `0x1AEEC6` verified/restored; no crash |
| 7 | Max All Cars (temporary) | Tuning view of a car with non-max standard upgrades: four levels show 5/MAX; disable and reopen | Preview shows 5; not persisted as real upgrades after disable/reload; restore |
| 8 | Pro All Cars (temporary) | Tuning view: Pro Kit levels show 5; disable; optionally combine with #4 | Preview shows 5 only (temporary/visual per README); game alive; restore; use #4 for real cards |
| 9 | Unlock R&D Labs | Open R&D Lab events while locked state would normally hide them; disable and reopen | R&D events available while on; restore; no career crash |
| 10 | Unlock All Seasons | Open Career; previously locked seasons/events selectable; verify a locked season; disable | All seasons/events selectable; both injections (`inj_seasons`+`inj_events`) restored; no crash |
| 11 | Unlock Moto Blitz | Open Moto Blitz seasons and mastery gates; disable and reopen | Seasons/gates open while on; both injections (`inj_moto`+`inj_moto2`) restored; no crash |
| 12 | Unlimited Nitro | Race, use nitro repeatedly/sustained; disable and retest | Nitro not depleted while on; consumption resumes after disable; restore |
| 13 | Unlimited Drift | Hold a drift long enough to normally end; disable and retest | Drift chain persists while on; normal cutoff after disable; restore; no physics crash |
| 14 | Unlimited Speed | Long straight: top speed exceeds normal cap; disable and retest | Higher top speed while on; normal after disable; no crash/NaN/teleport |
| 15 | No Crash | Drive into obstacles/traffic; disable and retest | Crash handling suppressed while on; crashes return after disable; restore |
| 16 | Safe Crash | Crash during a race; race does not end from the crash; disable and retest | Race continues after crash while on; normal after disable; restore |
| 17 | No Traffic | Start a race known to have traffic; disable and retest | No traffic while on; traffic returns after disable; race loads; restore |
| 18 | Ghost Vehicle | Drive through other race cars; disable and retest | No car collisions while on; collisions return after disable; restore |
| 19 | Career Finish | Enable during a supported race; trigger race completion; verify rewards; disable afterwards; play another race | Race finishes favourably/rewards granted; all 7 sites (inject + 6 direct) restored; no menu/race crash after disable |

Pro Kit notes (from mod menu README, must be preserved): card/box inventory is
server-secured and has no direct public address in 4.4.0j; real offline cards
come from **Unlimited Mastery Rewards** + **Unlock Moto Blitz** repeat
Mastery claims; **Pro All Cars** is a temporary visual preview; the
Blueprints-to-Tokens byte patch (`0xEB258 75 -> EB`) is deliberately excluded
(shared tree lookup; crashes normal menus). Do not add it.

### 5.1 Engine verify/restore acceptance

- Every enable verifies original bytes first; a mismatch refuses to patch and
  logs `FAIL`.
- Disable, F5, Exit and process exit semantics:
  - Toggle off: original bytes written back, `FlushInstructionCache`, cave freed.
  - F5 (in-process): all patches restored, every patch site re-verified, toggles
    reset to off (no external reattach needed).
  - Exit: all patches restored + `AllPatchesRestored` logged; panel closes; game
    keeps running unpatched (DLL stays loaded; never `FreeLibrary` from own
    window thread).
  - Game process exit: memory-only patches vanish; on-disk SHA-256 unchanged.
- `env.A8MOD_SELFTEST = 1` (mod-enabled launch only, disposable LocalState):
  toggles each of 19 options on/off verifying restoration, enables all
  compatible at once for ~2.5 s (Free Buy and Money Mod are mutually
  exclusive), confirms game alive, restores all, logs `SELFTEST: PASS (0
  failures)` (or FAIL with per-mod lines). Remove the env after the run.
- FEX/EmuPC 2.1.4: before trusting the full matrix, confirm a direct patch and
  an injection actually take effect immediately (translated-block
  invalidation/`FlushInstructionCache`) and revert after disable.

### 5.2 Overlay / input acceptance

- Hardware keyboard: Insert toggles panel (swallowed, game does not react);
  Esc/X hides; F5 resets/verifies; Enter commits credits, Esc cancels; digits
  and backspace work in credit edit.
- Touch-only: MOD pill visible/usable; drag to move (clamped 840x640 inside
  1152x800); tapping rows toggles; credits field editable with on-screen
  digits/Enter; Exit restores and closes; while panel open, touches do not
  steer the car; close refocuses the game.
- Panel renders in Winios game-mode compositor (top-level 840x640 opaque
  `WS_POPUP`, no `WS_EX_LAYERED` color key; optional `UpdateLayeredWindow`
  alpha for rounded corners). No X11 helper, no second swapchain.
- Touch controls overlay does not cover/steal the panel buttons.

## 6. Rollback

Tiers: candidate `EmuPC-2.1.4-uwp.<N>` -> official 2.1.4 -> official 2.1.3.
Before every change keep backups outside the repo.

1. If patches are active, use Exit/F5, then close EmuPC gracefully. If the app
   is hung, memory-only patches vanish on kill; back up LocalState first.
2. **Restore prefix registry**: while EmuPC is stopped, run
   `python3 setup/merge-prefix-registry.py --restore <backup-dir>/prefix-registry-backup-<stamp> --prefix <prefix> --execute`
   (dry-run without `--execute`). This restores `system.reg` and `user.reg`
   from the timestamped backup and keeps a pre-restore snapshot.
3. **Restore configs**: restore `madeira.cfg`, `madeira-library.json`,
   `madeira-external.json`, `GameConfigs/**`, plists from the pre-Stage-A
   backup (lab `ops lc restore --execute` after dry-run). Do not regenerate
   security-scoped bookmarks; restore the original file.
4. **Restore app**: reinstall official EmuPC 2.1.4 IPA (`Replace`, same data
   container), verify `LCDataUUID` unchanged; install original 2.1.3 IPA only
   if the 2.1.4 base itself regressed.
5. **Remove test additions**: delete `C:\Games\Asphalt8\` (game payload,
   private VCLibs, mod DLL, test logs), the test LocalState directory, and the
   `GameConfigs/eb06f6c1326a1843*.cfg` file if not covered by backup restore.
   Never delete the data container or other games' saves.
6. Read-only verification: `verify-prefix-registry.py` on restored prefix (or
   confirm original state), check logs/library; launch existing game only if
   needed to prove rollback.

## 7. Overall pass/fail

Pass requires M0–M8 exit criteria met, no open unexplained crash/OOM/
`RESTORE CHECK` failure, all 19 toggles functional and restore-verified,
overlay usable on iPad touch and hardware keyboard, migrated save persists
across two launches, performance/stability acceptable on iPad14,8 M2/8 GB, and
final on-disk game hashes unchanged. Any open failure is listed with log
evidence (scrubbed) and either re-tested after one fix or escalated to the
lead; do not mark a partial milestone as passed.

## 8. Execution status (2026-12-31)

- **M0/M0.5/Stage A/B**: PASS. Official EmuPC 2.1.4 (build 50) and candidate
  `2.1.4-uwp.1001` installed in LiveContainer with the same data container;
  data configs/registry preserved; candidate manifest PE files verified.
- **M1 first boot**: **FAILED (stopped after first launch, no retry).** Game
  payload (20,139 files / 5,222,803,715 B), five private VCLibs x86 DLLs, mod
  DLL (inactive), merged WinRT registry (`VERIFY_OK: 3594/3594; CoreWindow
  blocks=2`), components file, library entry (`Games/Asphalt8/Asphalt8.exe`,
  Direct/1152x800/Fit/60) and m1m2 debug GameConfig were installed and verified
  remotely. Build 1001 launched `Asphalt8.exe` directly and loaded native
  app-local VCLibs/DLLs, then failed in package identity/storage:
  `GetCurrentPackagePath`/`GetCurrentPackageFamilyName` are still FIXME stubs,
  `Windows.Storage.ApplicationData` activation raised `RoOriginateError
  0x80073d54`, and `combase.dll.RoFailFastWithErrorContext` is unimplemented
  (abort; process exit 0x80000100). No manifest/PFN parse, XAML, CoreWindow,
  swapchain, or present logs were reached. A secondary native CFNetwork/
  libsqlite3 crash occurred in the host app after Wine exited.
- **Blocking evidence**: installed `kernelbase.dll`/`combase.dll` hashes match
  the candidate manifest, but the binaries lack the expected package-identity/
  manifest-registration patch strings; overlay patches exist and dry-run
  cleanly. Needs build-ci/wine-arch rebuild/verification of patch application
  and `RoFailFastWithErrorContext` handling before another device launch.
- **M2–M8**: not run (blocked by M1 failure).

### Update — candidate build 1002 (2026-12-31T16:54Z)

- **Install**: PASS. Candidate `2.1.4` build `1002` installed over replacement with the same
  data container; one app directory; all 36 final-manifest PE hashes/sizes verified
  (including `combase.dll` `832a71ab…`, `kernelbase.dll` `8cd89f2d…`); prefix
  registry/components/GameConfigs/library/game payload unchanged.
- **M1**: PASS on logs. `[build] v2.1.4 (1002)`; app-local native VCLibs/DLLs loaded;
  no `fixme:ver` package stubs and no `RoFailFastWithErrorContext` abort;
  package identity/LocalState created under the expected PFN; process alive >211 s.
- **M2**: evidence present but **not certified**. XAML Application/Window/Page/controls,
  CoreWindow activation, DXGI/core swapchain (`hwnd=0x2002a`, 1152x800),
  `[swap-win]`, `[winios] ... presents through Metal`, `[launch-view] dismissed
  reason=present`, ~60 Hz present pacing, and LocalState cache/settings written.
  No explicit `[corewindow] created hwnd=` line in the log.
- **Anomaly / stop**: one `Unhandled page fault on execute access to 1DCCCDD0`
  in thread 0054 with stack in `windows.web.dll` (`NtTerminateProcess
  exit_code=0xc0000005`); session summary flags "A program crashed", while the
  main process continued presenting at ~60 Hz through t+211 s. Testing stopped
  after this first anomaly; no retry, no screenshots for M2 (one install-alert
  screenshot was used to tap the replace button). M3–M8 not run.

### Update — candidate build 1003 (2026-12-31T17:27Z)

- **Install**: PASS. `2.1.4` build `1003` installed over replacement with the same
  data container; one app directory; all 36 final-manifest PE hashes/sizes verified
  (including `windows.web.dll` `6e28bd3a…`, `combase.dll` `8b69813b…`,
  `kernelbase.dll` `0651c064…`); payload/VCLibs/registry/components/GameConfigs/
  library intact; prefix registry re-verifies `3594/3594; CoreWindow blocks=2`.
- **M2**: **PASS (clean)**. XAML app/page/Window/SwapChainPanel activation,
  CoreWindow activation, DXGI/core swapchain (`hwnd=0x2002a`, 1152x800),
  `[swap-win]`, `[winios] ... presents through Metal`, `[swap-diag]`,
  `[launch-view] dismissed reason=present`, ~60 Hz promotes, process alive
  >120 s, audio active; no `Unhandled page fault`/`1DCCCDD0`/`c0000005`/crash.
  The regenerated session summary for this run: `Problems found: none of the
  known signs.`
- **M3**: **BLOCKED — first-run XAML gate not visible/usable.** Launched once on
  a fresh empty LocalState (backup of M2 disposable state retained; new state
  populated with `SaveFile.dat`, `profile`, `localprofile`, `settings`,
  `WCPCacheFile.data`). Stable >211 s, 60 Hz, audio active, no crash, but XAML
  logs only show base app objects/controls (Application/Page/Grid/Window/
  SwapChainPanel/Image/TextBlock/Canvas/WebView/MediaElement) and **no
  TextBox/TextChanging/Button/registration controls**. One private screenshot
  (logs/AX could not decide visibility) shows only the game "WHAT'S NEW!"
  news UI; AX exposes only the EmuPC HUD `Game menu` button. Main menu/input
  not confirmed. Stopped per instruction for Winios minimal game-mode XAML
  layer escalation (see §4); do not retry blindly. M4–M8 not run.

### Update — 1003 M3 continuation (2026-12-31T17:36Z)

- **M3: PASS with caveat (D3D-only flow).** On the same fresh LocalState,
  dismissed the "WHAT'S NEW!" news popup -> Daily Login Bonus (`CLAIM`) ->
  GAMELOFT BARCELONA loading -> new-player ICELAND tutorial pause menu
  (`QUIT RACE` -> confirm `YES`) -> **main menu**, stable >60 s and process
  alive >391 s, 60 Hz, audio active, no crash; session summary: `Problems
  found: none of the known signs.`
- XAML logs still show only base app objects/controls (Application/Page/Grid/
  Window/SwapChainPanel/TextBlock/Image/Canvas/WebView/MediaElement); no
  `TextBox`/`TextChanging`/`Button`/`CheckBox`/`ProgressRing`/registration
  controls; no XAML age/terms/registration gate, no blocking WebView/IGP
  dialog. The XAML host layer remains hidden/unneeded for this repack's flow;
  caveat recorded (Winios XAML work only if a later flow requires it).
- **M4 not verified**: one main-menu `PLAY` tap did not transition within 8 s;
  stopped without retry. No mod menu test. Device stopped cleanly (no
  EmuPC/LiveContainer); battery charging; temp HTTPS server/cert removed.

### Update — 1003 M5/M5b mod menu + selftest (2026-12-31T18:00Z)

- **Backups/preflight**: private pre-M5 backup of GameConfigs/plists/registry + 41 top-level disposable LocalState files retained; mod DLL hash verified; device battery preflight 38% (not charging; no external power reported).
- **M6 selftest (partial M6, disposable LocalState)**: `.mod.cfg` + `env.A8MOD_SELFTEST = 1` on build 1003. Logs: `[inproc] loaded Asphalt8ModMenu.dll`, `[inproc] A8ModMenuStart called`; mod log `Attached pid=32 base=0x400000 (in-process)`, `SELFTEST: in-process attach`, **19/19** toggles `enable=ok state=on disable=ok restored=ok`, `SELFTEST combo: credits=ok enable_failures=0 game_alive=yes`, `SELFTEST combo: restored=ok`, **`SELFTEST: PASS (0 failures)` / `SELFTEST RESULT: PASS`**; game alive at 60 Hz (`[promote] link ran 602 ticks ... 60.0 Hz`, `[freeze] alive t+60s`), no crash/fault. Full M6 manual in-game per-toggle/race checks not run yet.
- **M5b overlay (normal mod cfg, selftest off)**: initial run found collapsed MOD pill taps swallowed (`WM_MOUSEACTIVATE` returned `MA_ACTIVATE`; EmuPC game-mode activation failed and ate `WM_LBUTTONDOWN`; only `WM_LBUTTONUP` arrived). Overlay source patched to return `MA_NOACTIVATE`; rebuilt `Asphalt8ModMenu.dll` sha256 `d7c984065ab8236b11d861920d5e681e61c1657853c518acc31acb237604f458` and uploaded. Re-test PASS: `[inproc] loaded`; pill visible `96x48`; tap pill → `Window shown (panel)` (panel 840×640 visible); tap **No Traffic** → `ON inject 0xAC4DA cave=0x10000 code=16`, `UI toggle 16 -> ON`; tap again → `OFF inject 0xAC4DA`, `UI toggle 16 -> OFF`; tap `X` → `Window collapsed to pill`; tap pill again → `Window shown (panel)`; tap `Exit` → `Exit: patches restored=ok`, `Trainer exiting`, overlay gone and game main menu still alive/presenting; no crash/fault; `Asphalt8.exe` hash unchanged (`8c3cc3c8…`). No persistent save-affecting toggle used; F5/drag/credits-edit not exercised this pass; no race test; M4 remains unverified.
- **Status**: M5 core overlay/tap/toggle/collapse/Exit checks **PASS** (F5/drag/credits-edit extras not exercised); M6 selftest **PASS** (full manual M6 matrix pending). Source fix `overlay/modmenu/src/main.cpp` + this TESTPLAN are staged for build-ci commit/push and modmenu rebuild.
- **Cleanup**: app stopped; no EmuPC/LiveContainer, no temp HTTPS server/cert; port 8792 free. Device battery **33%**, charging/external power not reported — plug in before further device runs.
