#!/usr/bin/env python3
"""Simple structural/privacy scanner for build artifacts.

Patterns are supplied only at runtime (env var, private file or --patterns);
no personal patterns or data are stored in this repository. Matched text is
never printed (only the entry name and pattern index), so public CI logs do
not leak sensitive values.
"""
import argparse
import json
import os
from pathlib import Path
import re
import sys
import zipfile

BAD_NAME_PARTS = (
    "__MACOSX",
    ".DS_Store",
    "embedded.mobileprovision",
    ".mobileprovision",
    ".p12",
    ".pfx",
    "id_rsa",
    "id_ed25519",
)
GENERIC_PATTERNS = [
    ("local-home-path", re.compile(rb"/(?:home|Users)/(?!runner(?:/|$))[A-Za-z0-9._-]+")),
    ("windows-user-path", re.compile(rb"[A-Za-z]:\\\\Users\\\\[^\\\\\s]+")),
]


def load_patterns(args):
    raw = []
    env_name = args.patterns_env
    if env_name:
        value = os.environ.get(env_name, "")
        if value.strip():
            if value.lstrip().startswith("["):
                try:
                    parsed = json.loads(value)
                    if not isinstance(parsed, list):
                        raise ValueError("patterns JSON must be a list")
                    raw.extend(str(x) for x in parsed)
                except Exception as exc:
                    raise SystemExit(f"ERROR: cannot parse {env_name}: {exc}")
            else:
                raw.extend(value.splitlines())
    if args.patterns_file:
        p = Path(args.patterns_file)
        if not p.is_file():
            raise SystemExit(f"ERROR: patterns file not found: {p.name}")
        raw.extend(p.read_text(errors="replace").splitlines())
    raw.extend(args.patterns or [])
    patterns = []
    for i, item in enumerate(raw):
        item = item.strip()
        if not item or item.startswith("#"):
            continue
        try:
            patterns.append((f"pattern#{i + 1}", re.compile(item.encode("utf-8"))))
        except re.error as exc:
            raise SystemExit(f"ERROR: invalid pattern#{i + 1}: {exc}")
    if args.generic_content:
        patterns.extend(GENERIC_PATTERNS)
    return patterns


def check_name(name, findings):
    for bad in BAD_NAME_PARTS:
        if bad in name:
            findings.append((name, f"disallowed-name:{bad}"))
            return
    if name.startswith("/") or name.startswith("\\"):
        findings.append((name, "absolute-name"))
    parts = name.replace("\\", "/").split("/")
    if ".." in parts:
        findings.append((name, "path-traversal"))


def scan_bytes(label, data, patterns, findings):
    for plabel, rx in patterns:
        if rx.search(data):
            findings.append((label, plabel))


def scan_zip(path, patterns, findings, skip_content):
    with zipfile.ZipFile(path) as z:
        names = z.namelist()
        if len(names) != len(set(names)):
            findings.append((path.name, "duplicate-zip-entries"))
        for info in z.infolist():
            name = info.filename
            check_name(name, findings)
            st = (info.external_attr >> 16) & 0o170000
            if st == 0o120000:
                findings.append((name, "symlink-entry"))
            if info.is_dir() or skip_content or not patterns:
                continue
            data = z.read(info)
            scan_bytes(name, data, patterns, findings)


def scan_dir(root: Path, patterns, findings, skip_content):
    for p in sorted(root.rglob("*")):
        rel = p.relative_to(root).as_posix()
        check_name(rel, findings)
        if p.is_symlink():
            findings.append((rel, "symlink"))
            continue
        if p.is_dir():
            continue
        if not skip_content and patterns:
            scan_bytes(rel, p.read_bytes(), patterns, findings)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("targets", nargs="+", type=Path)
    ap.add_argument("--patterns-env", default=None)
    ap.add_argument("--patterns-file", default=None)
    ap.add_argument("--patterns", action="append", default=[])
    ap.add_argument("--generic-content", action="store_true")
    ap.add_argument("--skip-content", action="store_true")
    args = ap.parse_args()

    patterns = load_patterns(args)
    findings = []
    scanned = 0
    for target in args.targets:
        if not target.exists():
            raise SystemExit(f"ERROR: target not found: {target.name}")
        if target.is_dir():
            scan_dir(target, patterns, findings, args.skip_content)
            scanned += 1
        elif target.suffix.lower() in (".ipa", ".zip"):
            scan_zip(target, patterns, findings, args.skip_content)
            scanned += 1
        else:
            check_name(target.name, findings)
            if patterns and not args.skip_content:
                scan_bytes(target.name, target.read_bytes(), patterns, findings)
            scanned += 1
    if findings:
        for label, reason in findings:
            # label is a relative/entry name only; never the matched bytes
            print(f"FINDING {reason}: {label}", flush=True)
        print(f"PRIVACY SCAN FAILED: {len(findings)} finding(s), {len(patterns)} pattern(s)", file=sys.stderr)
        return 1
    print(f"Privacy scan OK: {scanned} target(s), {len(patterns)} pattern(s), 0 findings")
    return 0


if __name__ == "__main__":
    sys.exit(main())
