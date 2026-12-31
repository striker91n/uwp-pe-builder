#!/usr/bin/env python3
"""Collect PE files from build output dirs that differ from (or are added to)
the pinned base IPA's i386-windows farm. Pure standard library."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import sys
import zipfile

APP_PREFIX = "Payload/EmuPC.app/"
FARM = "i386-windows/"
SUFFIXES = {".dll", ".exe", ".drv", ".cpl", ".acm", ".ax", ".ocx", ".tlb", ".msstyles", ".com"}
SKIP_NAMES = {".gitkeep", ".gitignore", "README.md", "README"}


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def base_farm(base_ipa: Path):
    farm = {}
    with zipfile.ZipFile(base_ipa) as z:
        for info in z.infolist():
            if info.is_dir():
                continue
            name = info.filename
            if not name.startswith(APP_PREFIX + FARM):
                continue
            rel = name[len(APP_PREFIX + FARM):]
            if "/" in rel or not rel:
                continue
            farm[rel] = digest(z.read(info))
    if not farm:
        raise SystemExit(f"ERROR: no {FARM} entries in base IPA")
    return farm


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--base-ipa", required=True, type=Path)
    ap.add_argument("--build-dir", required=True, action="append", type=Path,
                    help="directory containing built i386 PE files (repeatable)")
    ap.add_argument("--out-dir", required=True, type=Path)
    args = ap.parse_args()

    base = base_farm(args.base_ipa)
    base_lower = {k.lower(): k for k in base}
    selected = {}
    for build_dir in args.build_dir:
        if not build_dir.is_dir():
            print(f"NOTE: build dir absent, skipping: {build_dir.name}", flush=True)
            continue
        for p in sorted(build_dir.iterdir()):
            if p.is_symlink():
                raise SystemExit(f"ERROR: refusing symlink in build dir: {p.name}")
            if not p.is_file():
                continue
            name = p.name
            if name in SKIP_NAMES or name.startswith("."):
                continue
            if p.suffix.lower() not in SUFFIXES:
                print(f"NOTE: ignoring non-PE build output: {name}", flush=True)
                continue
            if "/" in name or "\\" in name or name in (".", ".."):
                raise SystemExit(f"ERROR: unsafe build output name: {name!r}")
            data = p.read_bytes()
            if not data:
                raise SystemExit(f"ERROR: empty build output: {name}")
            sha = digest(data)
            canonical = base_lower.get(name.lower())
            if canonical is not None:
                if base[canonical] == sha:
                    continue  # unchanged from base
                if canonical != name:
                    raise SystemExit(f"ERROR: case differs from base farm name: {name} vs {canonical}")
                kind = "replaced"
            else:
                kind = "added"
            if name.lower() in selected and selected[name.lower()][1] != sha:
                raise SystemExit(f"ERROR: conflicting outputs for {name}")
            selected[name.lower()] = (name, sha, kind, data)

    if not selected:
        raise SystemExit("ERROR: no changed or added i386 PE outputs found")

    args.out_dir.mkdir(parents=True, exist_ok=True)
    for old in args.out_dir.iterdir():
        if old.is_file():
            old.unlink()
    rows = []
    for name, sha, kind, data in sorted(selected.values(), key=lambda x: x[0].lower()):
        dest = args.out_dir / name
        dest.write_bytes(data)
        os.chmod(dest, 0o644)
        rows.append(f"{kind}\t{FARM}{name}\t{sha}\n")
        print(f"{kind}: {FARM}{name} sha256={sha} size={len(data)}", flush=True)
    (args.out_dir.parent / "collected.tsv").write_text("".join(rows))
    print(f"Collected {len(rows)} file(s): "
          f"{sum(1 for r in rows if r.startswith('replaced'))} replaced, "
          f"{sum(1 for r in rows if r.startswith('added'))} added", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
