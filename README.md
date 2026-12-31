# uwp-pe-builder

Public build overlay for an **unofficial, modified EmuPC** build that adds a
PE-only UWP backport and an in-process mod loader. This repository contains
only build scripts, workflow definitions, patch/source overlays and notices.
It contains no games, no saves, no Microsoft runtime files, no IPAs, no
signing certificates, no device data and no personal information.

## Pinned upstream inputs

- EmuPC `v2.1.4` source: commit `0b4dee928be21bcaa24271eb3e5b18f96c3a7b7c`
  (official `EmuPC-2.1.4.ipa` SHA-256
  `d7e7ef35f19fee692415217677a9ba61a03cda10c2cf4e988155282944bca384`).
  Release page: <https://github.com/yabdelsa2862-lab/EmuPC/releases/tag/v2.1.4>
- wine-pogue patches: commit `258ee82ad718322ea7d3311b32f29fd2fd3f9360`
  (based on Wine 12.0-rc3), <https://github.com/geoffwoollams/wine-pogue>
- llvm-mingw `20260421`:
  - Linux x86_64 UCRT asset SHA-256
    `f8b8cce779affeab47bcaec6ce6e9e768b166094a366123ef64b2d0b389cc121`
  - macOS universal UCRT asset SHA-256
    `bd85a3975723815cef28dbbd2ca2cb0c926f6b348a12a0453f39f7af273cb3f7`

The workflow re-checks the latest upstream EmuPC release and fails if it is
newer than the pinned base, so a stale pin cannot silently build.

## Layout

| Path | Purpose |
|---|---|
| `.github/workflows/uwp-pe.yml` | GitHub Actions: Linux Wine i386 PE build, optional Linux mod DLL, optional macOS DXMT i386, optional macOS finalize/re-sign/verify |
| `tools/uwp/prepare-source.sh` | Fetch pinned EmuPC source + wine-pogue patches, vendor overlay files, install pinned llvm-mingw |
| `tools/uwp/build-pe-linux.sh` | Wine i386 PE build recipe (owned by the Wine port workstream) |
| `wine-backport/` | Wine 11.4 UWP PE backport sources/patches (owned by the Wine port workstream) |
| `dxmt-patches/`, `tools/uwp/build-dxmt.sh` | DXMT CoreWindow/Composition/in-process patches and recipe (owned by the graphics workstream) |
| `modmenu/`, `tools/uwp/build-modmenu.sh` | In-process mod DLL source/recipe (owned by the graphics/mod workstream) |
| `tools/uwp/collect-changed.py` | Select files that differ from (or are absent from) the pinned base IPA farm |
| `tools/uwp/verify_pe.py` | PE32/i386 header, section, export and import-closure checks against the pinned base IPA |
| `tools/uwp/finalize-ipa.sh` | Replace/add verified i386 DLLs in the official base IPA, update version/build, re-sign ad-hoc like upstream, verify and zip |
| `tools/uwp/privacy_scan.py` | Structural/privacy scanner (patterns supplied only via env or private list, never stored here) |

## Workflow notes

- `ubuntu-24.04`: Wine i386 PE modules and the mod DLL (llvm-mingw Linux).
- `macos-26`: DXMT i386 targets (`src/dxgi/dxgi.dll`, `src/d3d11/d3d11.dll`)
  and IPA finalize/re-sign/verify.
- **ccache** is enabled on every compiler job: installed via apt/Homebrew,
  `CCACHE_DIR` points to the workspace-local `.ccache` directory (never
  committed or uploaded as an artifact), `CCACHE_MAXSIZE` is capped
  (2G Linux / 1G macOS), `CCACHE_COMPILERCHECK=content`,
  `CCACHE_NOHASHDIR=1`, `CCACHE_BASEDIR` = workspace. The `.ccache` directory
  is saved by `actions/cache` under per-OS/toolchain/patched-tree keys with
  `restore-keys`; `ccache -z`/`ccache -s` are printed around builds.
  `tools/uwp/setup-ccache.sh` creates compiler wrapper directories for host
  tools and llvm-mingw cross compilers; macOS Meson picks up ccache from PATH.
  Cache keys include the patched-tree hashes so stale objects are not reused
  across incompatible source changes.
- All workflow runs use the default `GITHUB_TOKEN` with `contents: read`; no
  signing certificate, Apple ID, provisioning profile, password or personal
  secret is stored in this repository.
- Build artifacts are uploaded with 3-day retention. On a public repository
  GitHub Actions artifacts are public; this workflow uploads only compiled
  free-software PE outputs, manifests and verification data. It **does not
  upload the modified IPA** from a public repository (see "Public-release
  gate"). Never upload games, VCLibs, saves, device data or private logs.
- PRs from forks are not used; workflows only run from `workflow_dispatch`
  and `uwp-v*` tags in this repository.

## Public-release gate

The modified IPA is a derived work of EmuPC (GPL-3.0-or-later with the
Madeira Converter Exception) and incorporates wine-pogue code
(LGPL-3.0-or-later with a GPLv3 §7(b) attribution term). If this IPA is ever
distributed publicly:

- keep the `Based on wine-pogue by Geoff Woollams, https://github.com/geoffwoollams/wine-pogue`
  attribution in source, bundled notices and interactive legal notices
  (adding it to EmuPC's hard-coded Credits/About requires an app rebuild),
- publish complete corresponding source and build scripts at the exact
  commit/tag used,
- mark the build clearly as an unofficial modified version,
- exclude Microsoft runtime files (VCRedist, Wine Mono, VCLibs 12),
  game files and personal/device data.

Until that checklist is completed the modified IPA stays off public
artifacts and public releases.

## Licence / attribution

- EmuPC: GPL-3.0-or-later with the Madeira Converter Exception. See
  <https://github.com/yabdelsa2862-lab/EmuPC>.
- wine-pogue: patches and portions used here are LGPL-3.0-or-later; scripts
  and tooling are GPL-3.0-or-later; see `NOTICE` and `licenses/`.
- Required attribution notice: see `NOTICE` and
  `tools/uwp/wine-pogue-NOTICE.txt`.

No warranty. Not affiliated with or endorsed by the EmuPC, Madeira,
wine-pogue, Microsoft, Apple or any game publisher.
