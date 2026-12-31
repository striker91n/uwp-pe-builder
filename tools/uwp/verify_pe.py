#!/usr/bin/env python3
"""Verify staged i386 PE files against the pinned base IPA farm.

Pure standard-library PE parser (PE32 images only) checking:
  - MZ/PE signatures, machine 0x14c (i386), PE32 magic, no .debug sections
  - replaced vs added classification against base IPA i386-windows
  - import + delay-import closure over base farm + staged files (allowing only
    explicitly listed runtime-supplied DLLs such as Microsoft VCLibs 120)
  - no removed exports compared to the base DLL
  - writes a privacy-safe manifest (relative names and hashes only)
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys
import zipfile

APP_PREFIX = "Payload/EmuPC.app/i386-windows/"
FARM_DIR = "i386-windows"
DEFAULT_ALLOW_EXTERNAL = (
    "vccorlib120_app.dll,msvcp120_app.dll,msvcr120_app.dll,"
    "vcamp120_app.dll,vcomp120_app.dll"
)
ALLOWED_SUFFIXES = {".dll", ".exe", ".drv", ".cpl", ".acm", ".ax", ".ocx", ".tlb", ".msstyles", ".com"}


class PEError(Exception):
    pass


def u16(data, off):
    if off < 0 or off + 2 > len(data):
        raise PEError("truncated u16")
    return struct.unpack_from("<H", data, off)[0]


def u32(data, off):
    if off < 0 or off + 4 > len(data):
        raise PEError("truncated u32")
    return struct.unpack_from("<I", data, off)[0]


def u64(data, off):
    if off < 0 or off + 8 > len(data):
        raise PEError("truncated u64")
    return struct.unpack_from("<Q", data, off)[0]


class PE:
    def __init__(self, data: bytes, name: str):
        self.data = data
        self.name = name
        if len(data) < 0x40 or data[:2] != b"MZ":
            raise PEError("not an MZ image")
        pe_off = u32(data, 0x3C)
        if pe_off + 24 > len(data) or data[pe_off:pe_off + 4] != b"PE\0\0":
            raise PEError("invalid PE signature")
        self.machine = u16(data, pe_off + 4)
        nsec = u16(data, pe_off + 6)
        opt_size = u16(data, pe_off + 20)
        opt_off = pe_off + 24
        if opt_off + opt_size > len(data) or opt_size < 96:
            raise PEError("invalid optional header size")
        self.magic = u16(data, opt_off)
        if self.magic == 0x10B:
            self.image_base = u32(data, opt_off + 28)
            num_dd = u32(data, opt_off + 92)
            dd_off = opt_off + 96
        elif self.magic == 0x20B:
            self.image_base = u64(data, opt_off + 24)
            num_dd = u32(data, opt_off + 108)
            dd_off = opt_off + 112
        else:
            raise PEError(f"unknown optional header magic 0x{self.magic:x}")
        max_dd = max(0, (opt_off + opt_size - dd_off) // 8)
        self.num_dd = min(num_dd, max_dd)
        self.dd = []
        for i in range(self.num_dd):
            self.dd.append((u32(data, dd_off + i * 8), u32(data, dd_off + i * 8 + 4)))
        sec_off = opt_off + opt_size
        if sec_off + nsec * 40 > len(data):
            raise PEError("truncated section table")
        self.sections = []
        for i in range(nsec):
            off = sec_off + i * 40
            raw = data[off:off + 8]
            nm = raw.split(b"\0", 1)[0].decode("latin1", "replace")
            vsize = u32(data, off + 8)
            vaddr = u32(data, off + 12)
            rawsize = u32(data, off + 16)
            rawptr = u32(data, off + 20)
            self.sections.append((nm, vaddr, vsize, rawptr, rawsize))

    def rva(self, rva):
        if rva == 0:
            return None
        for _nm, vaddr, _vsize, rawptr, rawsize in self.sections:
            if rawsize and vaddr <= rva < vaddr + rawsize:
                off = rawptr + (rva - vaddr)
                if 0 <= off < len(self.data):
                    return off
        return None

    def cstr(self, rva):
        off = self.rva(rva)
        if off is None:
            return None
        end = self.data.find(b"\0", off, min(len(self.data), off + 512))
        if end < 0:
            end = min(len(self.data), off + 512)
        return self.data[off:end].decode("latin1", "replace")

    def imports(self):
        if len(self.dd) <= 1:
            return set()
        rva, size = self.dd[1]
        if not rva or not size:
            return set()
        off = self.rva(rva)
        if off is None:
            return set()
        out = set()
        for _ in range(4096):
            if off + 20 > len(self.data):
                break
            orig, ts, fwd, name_rva, first = struct.unpack_from("<IIIII", self.data, off)
            if orig == 0 and ts == 0 and fwd == 0 and name_rva == 0 and first == 0:
                break
            nm = self.cstr(name_rva)
            if nm:
                out.add(nm.lower())
            off += 20
        return out

    def delayed_imports(self):
        if len(self.dd) <= 13:
            return set()
        rva, size = self.dd[13]
        if not rva or not size:
            return set()
        off = self.rva(rva)
        if off is None:
            return set()
        out = set()
        for _ in range(4096):
            if off + 32 > len(self.data):
                break
            attrs, name_field = struct.unpack_from("<II", self.data, off)
            rest = self.data[off + 8:off + 32]
            if attrs == 0 and name_field == 0 and rest == b"\0" * 24:
                break
            nrva = name_field if (attrs & 1) else (name_field - self.image_base if name_field else 0)
            if nrva and 0 <= nrva < 0xFFFFFFFF:
                nm = self.cstr(nrva)
                if nm:
                    out.add(nm.lower())
            off += 32
        return out

    def exports(self):
        if not self.dd:
            return set()
        rva, size = self.dd[0]
        if not rva or not size:
            return set()
        off = self.rva(rva)
        if off is None or off + 40 > len(self.data):
            return set()
        n_names = u32(self.data, off + 24)
        names_rva = u32(self.data, off + 32)
        if not n_names or not names_rva:
            return set()
        names_off = self.rva(names_rva)
        if names_off is None:
            return set()
        out = set()
        for i in range(min(n_names, 65536)):
            if names_off + i * 4 + 4 > len(self.data):
                break
            nm = self.cstr(u32(self.data, names_off + i * 4))
            if nm:
                out.add(nm)
        return out

    def debug_sections(self):
        bad = []
        for nm, *_ in self.sections:
            low = nm.lower()
            if low.startswith(".debug") or ".debug_" in low or low in (".stab", ".stabstr"):
                bad.append(nm)
        return bad


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def base_farm(path: Path):
    farm = {}
    seen = set()
    with zipfile.ZipFile(path) as z:
        for info in z.infolist():
            if info.is_dir():
                continue
            name = info.filename
            if name in seen:
                raise SystemExit(f"ERROR: duplicate IPA entry: {name}")
            seen.add(name)
            st = (info.external_attr >> 16) & 0o170000
            if st == 0o120000:
                raise SystemExit(f"ERROR: symlink in base IPA: {name}")
            if not name.startswith(APP_PREFIX):
                continue
            rel = name[len(APP_PREFIX):]
            if "/" in rel or not rel:
                continue
            farm[rel] = z.read(info)
    if not farm:
        raise SystemExit("ERROR: base IPA has no i386-windows farm")
    return farm


def parse_allowlist(text: str):
    return {x.strip().lower() for x in text.split(",") if x.strip()}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--base-ipa", required=True, type=Path)
    ap.add_argument("--pe-dir", required=True, type=Path,
                    help="directory of staged PE files (flat); placed under i386-windows/")
    ap.add_argument("--out", required=True, type=Path)
    ap.add_argument("--allow-external", default=DEFAULT_ALLOW_EXTERNAL,
                    help="comma-separated runtime-supplied DLL names allowed to stay unresolved")
    ap.add_argument("--base-tag", default="v2.1.4")
    ap.add_argument("--base-commit", default="0b4dee928be21bcaa24271eb3e5b18f96c3a7b7c")
    args = ap.parse_args()

    errors = []
    if not args.base_ipa.is_file():
        print("ERROR: base IPA not found", file=sys.stderr)
        return 1
    base_sha = sha256(args.base_ipa.read_bytes())
    base = base_farm(args.base_ipa)
    base_lower = {k.lower(): k for k in base}

    allow_ext = parse_allowlist(args.allow_external)
    if not args.pe_dir.is_dir():
        print(f"ERROR: staged PE dir missing: {args.pe_dir.name}", file=sys.stderr)
        return 1

    staged = {}
    for p in sorted(args.pe_dir.iterdir()):
        if p.is_symlink():
            errors.append(f"symlink in staged dir: {p.name}")
            continue
        if not p.is_file():
            continue
        name = p.name
        if name.startswith(".") or p.suffix.lower() not in ALLOWED_SUFFIXES:
            errors.append(f"unexpected staged file: {name}")
            continue
        if "/" in name or "\\" in name or name in (".", ".."):
            errors.append(f"unsafe staged name: {name!r}")
            continue
        key = name.lower()
        if key in staged:
            errors.append(f"duplicate staged name (case-insensitive): {name}")
            continue
        staged[key] = (name, p.read_bytes())
    if not staged:
        errors.append("no staged PE files found")
    if errors:
        for e in errors:
            print(f"ERROR: {e}", file=sys.stderr)
        return 1

    overlay = dict(base)
    for key, (name, data) in staged.items():
        canonical = base_lower.get(key)
        if canonical is not None and canonical != name:
            errors.append(f"staged name case differs from base: {name} vs {canonical}")
            continue
        if canonical is not None:
            del overlay[canonical]
        overlay[name] = data
    overlay_lower = {k.lower() for k in overlay}
    api_sets = "apisetschema.dll" in overlay_lower

    def unresolved(imports, present_lower):
        missing = set()
        for imp in imports:
            low = imp.lower()
            if low in present_lower or low in allow_ext:
                continue
            if api_sets and (low.startswith("api-ms-") or low.startswith("ext-ms-")):
                continue
            missing.add(low)
        return missing

    base_present_lower = {k.lower() for k in base}
    manifest = {
        "schema": 1,
        "base": {"tag": args.base_tag, "commit": args.base_commit, "ipa_sha256": base_sha},
        "farm": FARM_DIR,
        "external_import_allowlist": sorted(allow_ext),
        "base_farm_files": len(base),
        "replaced": [],
        "added": [],
    }
    ok_replaced = 0
    ok_added = 0
    for key in sorted(staged):
        name, data = staged[key]
        rel = f"{FARM_DIR}/{name}"
        if len(data) < 64:
            errors.append(f"{rel}: file too small")
            continue
        try:
            pe = PE(data, name)
        except PEError as exc:
            errors.append(f"{rel}: {exc}")
            continue
        if pe.machine != 0x14C:
            errors.append(f"{rel}: wrong machine 0x{pe.machine:x} (expected 0x14c)")
        if pe.magic != 0x10B:
            errors.append(f"{rel}: not PE32 (magic 0x{pe.magic:x})")
        dbg = pe.debug_sections()
        if dbg:
            errors.append(f"{rel}: unstripped debug sections present: {dbg}")
        imports = pe.imports() | pe.delayed_imports()
        exports = pe.exports()
        present = set(overlay_lower)
        new_missing = unresolved(imports, present)
        canonical = base_lower.get(key)
        entry = {
            "path": rel,
            "sha256": sha256(data),
            "size": len(data),
            "machine": "0x14c",
            "imports": len(imports),
            "exports": len(exports),
        }
        if canonical is not None:
            base_bytes = base[canonical]
            entry["base_sha256"] = sha256(base_bytes)
            if entry["sha256"] == entry["base_sha256"]:
                errors.append(f"{rel}: staged file is unchanged from base")
            try:
                bpe = PE(base_bytes, canonical)
                base_imports = bpe.imports() | bpe.delayed_imports()
                base_missing = unresolved(base_imports, base_present_lower)
                removed = sorted(bpe.exports() - exports)
                base_exports = bpe.exports()
                entry["exports_removed"] = removed[:50]
                entry["exports_removed_count"] = len(removed)
                entry["exports_added_count"] = len(exports - base_exports)
                if removed:
                    errors.append(f"{rel}: removed exports vs base: {removed[:10]}"
                                  + (" ..." if len(removed) > 10 else ""))
            except PEError as exc:
                errors.append(f"{rel}: base DLL parse failed: {exc}")
                base_missing = set()
            new_missing = new_missing - base_missing
            if new_missing:
                errors.append(f"{rel}: new missing imports: {sorted(new_missing)[:20]}")
            else:
                ok_replaced += 1
                manifest["replaced"].append(entry)
        else:
            entry["base_sha256"] = None
            if new_missing:
                errors.append(f"{rel}: unresolved imports in added DLL: {sorted(new_missing)[:20]}")
            else:
                ok_added += 1
                manifest["added"].append(entry)
        print(f"checked {rel}: imports={len(imports)} exports={len(exports)}"
              + (f" missing={sorted(new_missing)[:8]}" if new_missing else " missing=0"),
              flush=True)

    manifest["staged_count"] = len(staged)
    manifest["result"] = "ok" if not errors else "failed"
    if errors:
        for e in errors:
            print(f"ERROR: {e}", file=sys.stderr)
        print(f"PE verification FAILED: {len(errors)} issue(s)", file=sys.stderr)
        return 1
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
    print(f"PE OK: {ok_replaced} replaced, {ok_added} added; "
          f"base farm {len(base)} files; manifest written")
    return 0


if __name__ == "__main__":
    sys.exit(main())
