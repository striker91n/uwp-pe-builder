#!/usr/bin/env python3
"""Offline merge of the global WinRT class registry into an existing EmuPC prefix.

This is intended to be run on the host (not on the iPad) against a COPY of
the prefix pulled from the device, or on the device container via a host
mount, with EmuPC/LiveContainer stopped. It never touches the live device
itself. EmuPC deliberately does not run wineboot on iOS, so new WinRT class
registrations must be merged into the prefix's system.reg while EmuPC is
stopped, with backups.

    python3 setup/merge-prefix-registry.py --prefix /path/to/wine-prefix
        (dry run: prints what would change, writes nothing)

    python3 setup/merge-prefix-registry.py --prefix /path/to/wine-prefix \
        --backup-dir /path/to/registry-backups --execute

    python3 setup/verify-prefix-registry.py --prefix /path/to/wine-prefix
        (check the merged result; exits non-zero on failure)

Rollback:
    python3 setup/merge-prefix-registry.py --restore /path/to/backup-dir \
        [--prefix /path/to/wine-prefix] --execute

Backups are timestamped and contain system.reg and user.reg, with a small
SHA256 manifest. They must be written outside the overlay repository and
outside the prefix; the script refuses backup locations inside either.

Only relative/CLI-provided paths are used; no device IDs, game files,
Microsoft DLLs, saves, or personal data are read or written by this script.
"""

import argparse
import datetime
import hashlib
import json
import os
import shutil
import sys
import tempfile

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(SCRIPT_DIR)
sys.dont_write_bytecode = True  # avoid __pycache__ with local paths inside the repo
sys.path.insert(0, SCRIPT_DIR)

import registry_common as rc  # noqa: E402

DEFAULT_REG = os.path.join(SCRIPT_DIR, "asphalt8-winrt-classes.reg")
FILES = ("system.reg", "user.reg")


def is_within(path, parent):
    try:
        return os.path.commonpath([os.path.abspath(path), os.path.abspath(parent)]) == os.path.abspath(parent)
    except ValueError:
        return False


def backup_prefix(prefix, backup_dir, dry_run):
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    dest = os.path.join(os.path.abspath(backup_dir), "prefix-registry-backup-" + stamp)
    n = 1
    while os.path.exists(dest):
        dest = os.path.join(os.path.abspath(backup_dir),
                            "prefix-registry-backup-%s-%d" % (stamp, n))
        n += 1
    files = []
    for name in FILES:
        src = os.path.join(prefix, name)
        if os.path.isfile(src):
            files.append(name)
    if "system.reg" not in files:
        raise SystemExit("error: %s has no system.reg" % prefix)
    if dry_run:
        print("would back up %s -> %s" % (", ".join(files), dest))
        return dest, files
    os.makedirs(dest, exist_ok=True)
    manifest = {"format": "emupc-prefix-registry-backup-v1", "created_utc": stamp, "files": {}}
    for name in files:
        src = os.path.join(prefix, name)
        dst = os.path.join(dest, name)
        shutil.copy2(src, dst)
        manifest["files"][name] = {"sha256": rc.sha256_file(src), "size": os.path.getsize(src)}
    with open(os.path.join(dest, "manifest.json"), "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2, sort_keys=True)
        f.write("\n")
    print("backup written: %s (%s)" % (dest, ", ".join(files)))
    return dest, files


def restore_backup(backup_dir, prefix, execute):
    backup_dir = os.path.abspath(backup_dir)
    stamp_dirs = sorted(
        d for d in os.listdir(backup_dir)
        if d.startswith("prefix-registry-backup-") and os.path.isdir(os.path.join(backup_dir, d))
    ) if os.path.isdir(backup_dir) else []
    src_dir = backup_dir
    if not os.path.isfile(os.path.join(src_dir, "system.reg")) and stamp_dirs:
        src_dir = os.path.join(backup_dir, stamp_dirs[-1])
    if not os.path.isfile(os.path.join(src_dir, "system.reg")):
        raise SystemExit("error: no system.reg in backup directory %s" % backup_dir)
    manifest = {}
    mpath = os.path.join(src_dir, "manifest.json")
    if os.path.isfile(mpath):
        try:
            manifest = json.load(open(mpath, encoding="utf-8")).get("files", {})
        except ValueError:
            print("warning: ignoring malformed backup manifest", file=sys.stderr)
    if prefix is None:
        # Backups made by this tool do not store the prefix path; ask for it explicitly.
        raise SystemExit("error: --prefix <dir> is required with --restore")
    prefix = os.path.abspath(prefix)
    plan = []
    for name in FILES:
        src = os.path.join(src_dir, name)
        if not os.path.isfile(src):
            continue
        if manifest.get(name, {}).get("sha256") not in (None, rc.sha256_file(src)):
            raise SystemExit("error: backup checksum mismatch for %s" % name)
        dst = os.path.join(prefix, name)
        plan.append((src, dst))
    if not plan:
        raise SystemExit("error: backup has no system.reg/user.reg files")
    print("restore %s -> %s" % (src_dir, prefix))
    for src, dst in plan:
        print("  %s -> %s (%d bytes)" % (os.path.basename(src), dst, os.path.getsize(src)))
    if not execute:
        print("dry-run: nothing written (use --execute to restore)")
        return 0
    # Safety: keep a pre-restore snapshot beside the target prefix, outside the repo.
    prefix_parent = os.path.dirname(prefix.rstrip(os.sep))
    pre_dir = os.path.join(prefix_parent, "prefix-registry-prerestore-" +
                           datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%SZ"))
    if is_within(pre_dir, REPO_ROOT):
        raise SystemExit("error: prefix parent is inside the overlay repository; refusing to write backups there")
    os.makedirs(pre_dir, exist_ok=True)
    for name in FILES:
        cur = os.path.join(prefix, name)
        if os.path.isfile(cur):
            shutil.copy2(cur, os.path.join(pre_dir, name))
    print("pre-restore snapshot: %s" % pre_dir)
    for src, dst in plan:
        fd, tmp = tempfile.mkstemp(prefix=os.path.basename(dst) + ".", dir=os.path.dirname(dst))
        os.close(fd)
        try:
            shutil.copy2(src, tmp)
            os.replace(tmp, dst)
        finally:
            if os.path.exists(tmp):
                os.unlink(tmp)
    print("restore complete")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--prefix", help="EmuPC prefix directory containing system.reg and user.reg")
    ap.add_argument("--registry", default=DEFAULT_REG,
                    help="generated REGEDIT4 file (default: setup/asphalt8-winrt-classes.reg)")
    ap.add_argument("--backup-dir", help="directory outside the repo/prefix for timestamped backups")
    ap.add_argument("--execute", action="store_true", help="write changes (default is a dry run)")
    ap.add_argument("--allow-any-override", action="store_true",
                    help="allow changing an existing DllPath outside the known duplicate overrides")
    ap.add_argument("--restore", metavar="BACKUP_DIR",
                    help="restore system.reg/user.reg from a backup directory (with --prefix and --execute)")
    args = ap.parse_args()

    if args.restore:
        return restore_backup(args.restore, args.prefix, args.execute)

    if not args.prefix:
        ap.error("--prefix is required")
    prefix = os.path.abspath(args.prefix)
    system_reg = os.path.join(prefix, "system.reg")
    user_reg = os.path.join(prefix, "user.reg")
    if not os.path.isfile(system_reg):
        raise SystemExit("error: %s not found" % system_reg)
    if not os.path.isdir(prefix):
        raise SystemExit("error: prefix directory not found: %s" % prefix)

    generated, reg_warnings = rc.load_generated_reg(args.registry)
    for w in reg_warnings:
        print("registry warning: " + w, file=sys.stderr)

    raw = open(system_reg, "rb").read()
    try:
        text = raw.decode("utf-8", errors="surrogateescape")
    except Exception as e:
        raise SystemExit("error: cannot decode system.reg: %s" % e)
    preamble, blocks, eol = rc.parse_wine_registry(text)
    if not blocks:
        raise SystemExit("error: no registry keys found in %s" % system_reg)

    # Index existing blocks (case-insensitive key path).
    index = {}
    dup_keys = []
    for b in blocks:
        if b.key is None:
            continue
        if b.normkey in index:
            dup_keys.append(b.key)
        index.setdefault(b.normkey, b)
    dup_activatable = [k for k in dup_keys if "\\activatableclassid\\" in k.lower()]
    if dup_activatable:
        raise SystemExit("error: system.reg already has duplicate ActivatableClassId keys: %s" %
                         "; ".join(dup_activatable[:5]))

    whitelist_lower = {d.lower() for d in rc.TARGET_DLLS}
    plan_add = []       # (view, cls, new_key, new_dllpath)
    plan_update = []    # (block, view, cls, old, new, reason)
    conflicts = []
    unchanged = 0
    for view_name, prefix_key in rc.VIEW_PREFIXES.items():
        for cls, dllpath in generated[view_name].items():
            if "\\" in cls or "]" in cls or "\n" in cls:
                raise SystemExit("error: unsafe class name in generated registry: %r" % cls)
            key = prefix_key + "\\" + cls
            b = index.get(key.lower())
            if b is None:
                plan_add.append((view_name, cls, key, dllpath))
                continue
            old = b.dllpath()
            if old is not None and rc.normalize_win_path(old) == rc.normalize_win_path(dllpath):
                unchanged += 1
                continue
            old_base = rc.dll_basename(old) if old else ""
            allowed = (cls in rc.DELIBERATE_OVERRIDES or
                       old_base in whitelist_lower or
                       args.allow_any_override)
            if not allowed:
                conflicts.append("%s view: %s has DllPath %r, expected %r" %
                                 (view_name, cls, old, dllpath))
                continue
            reason = "override" if cls in rc.DELIBERATE_OVERRIDES else "duplicate-owner"
            plan_update.append((b, view_name, cls, old, dllpath, reason))

    if conflicts:
        print("CONFLICTS (not applied; resolve with --allow-any-override only after review):", file=sys.stderr)
        for c in conflicts:
            print("  " + c, file=sys.stderr)
        raise SystemExit(2)

    print("registry merge plan for %s" % system_reg)
    print("  generated classes: %d (%d keys across both HKLM views)" %
          (len(generated["global"]), len(generated["global"]) + len(generated["wow"])))
    print("  add: %d  update: %d  unchanged: %d" %
          (len(plan_add), len(plan_update), unchanged))
    for _view, cls, key, dllpath in plan_add[:12]:
        print("    + %s -> %s" % (cls, dllpath))
    if len(plan_add) > 12:
        print("    ... %d more additions" % (len(plan_add) - 12))
    for _b, view, cls, old, new, reason in plan_update:
        print("    ~ %s [%s] %s -> %s (%s)" % (cls, view, old, new, reason))

    if not args.execute:
        print("dry-run: no files written (backup and --execute required to apply)")
        return 0

    if not args.backup_dir:
        raise SystemExit("error: --backup-dir is required with --execute (outside the repo and prefix)")
    backup_dir = os.path.abspath(args.backup_dir)
    if is_within(backup_dir, REPO_ROOT):
        raise SystemExit("error: backup directory must be outside the overlay repository")
    if is_within(backup_dir, prefix):
        raise SystemExit("error: backup directory must be outside the prefix")

    # Apply to in-memory blocks.
    for b, _view, _cls, _old, new, _reason in plan_update:
        b.set_dllpath(new)
    newline = eol
    # Build added blocks in deterministic order (same as generated file order).
    addition_text = []
    for view_name, cls, key, dllpath in plan_add:
        addition_text.append("[%s]%s" % (rc.escape_wine_key(key), newline))
        addition_text.append('"DllPath"="%s"%s' % (rc.escape_reg_string(dllpath), newline))
        addition_text.append(newline)
    out_text = "".join(preamble) + "".join("".join(b.lines) for b in blocks)
    if out_text and not out_text.endswith(newline):
        out_text += newline
    out_text += "".join(addition_text)

    # Validate the merged result by parsing it again before writing anything.
    _pre2, blocks2, _eol2 = rc.parse_wine_registry(out_text)
    result = rc.validate_generated_against_system_reg(generated, blocks2)
    if not result["ok"]:
        print("internal validation failed; no files written:", file=sys.stderr)
        for p in result["problems"]:
            print("  " + p, file=sys.stderr)
        return 3

    backup_path, _files = backup_prefix(prefix, backup_dir, dry_run=False)

    fd, tmp = tempfile.mkstemp(prefix="system.reg.", dir=prefix)
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(out_text.encode("utf-8", errors="surrogateescape"))
        os.replace(tmp, system_reg)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)

    # Re-read the written file and validate once more on disk.
    written_text = open(system_reg, "rb").read().decode("utf-8", errors="surrogateescape")
    _p3, blocks3, _e = rc.parse_wine_registry(written_text)
    final = rc.validate_generated_against_system_reg(generated, blocks3)
    if not final["ok"]:
        print("post-write validation failed; restoring backup", file=sys.stderr)
        shutil.copy2(os.path.join(backup_path, "system.reg"), system_reg)
        for p in final["problems"]:
            print("  " + p, file=sys.stderr)
        return 4
    print("merged: add=%d update=%d unchanged=%d; system.reg written (%d bytes)" %
          (len(plan_add), len(plan_update), unchanged, os.path.getsize(system_reg)))
    print("verify with: python3 setup/verify-prefix-registry.py --prefix %s" % args.prefix)
    return 0


if __name__ == "__main__":
    sys.exit(main())
