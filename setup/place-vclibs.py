#!/usr/bin/env python3
"""Place the private Microsoft VCLibs 12.0 x86 app DLLs beside Asphalt8.exe.

The Microsoft package is NOT part of this repository and is never downloaded
or bundled by this script. Provide a privately obtained, user-owned copy of
Microsoft.VCLibs.120.00 (12.0.21005.1, x86) as a local .appx at run time.

On the iPad, the target folder is the EmuPC game folder:

    C:\\Games\\Asphalt8\\

(i.e. <emupc-prefix>/drive_c/Games/Asphalt8 on the host/container copy, or the
same Windows path through the EmuPC UI). Only these five DLLs are extracted:

    vccorlib120_app.dll
    msvcp120_app.dll
    msvcr120_app.dll
    vcamp120_app.dll
    vcomp120_app.dll

The per-game EmuPC config must force native loading for all five:

    env.WINEDLLOVERRIDES = vccorlib120_app,msvcp120_app,msvcr120_app,vcamp120_app,vcomp120_app=n,b

Never commit the .appx or the extracted Microsoft DLLs to the overlay repo or
any public artifact.

Examples:
    python3 setup/place-vclibs.py --appx <private-vclibs120x86.appx> --dest <prefix>/drive_c/Games/Asphalt8 --dry-run
    python3 setup/place-vclibs.py --appx <private-vclibs120x86.appx> --dest <prefix>/drive_c/Games/Asphalt8
    python3 setup/place-vclibs.py --check-only --dest <prefix>/drive_c/Games/Asphalt8
"""

import argparse
import hashlib
import os
import struct
import sys
import zipfile

EXPECTED = (
    "vccorlib120_app.dll",
    "msvcp120_app.dll",
    "msvcr120_app.dll",
    "vcamp120_app.dll",
    "vcomp120_app.dll",
)
OVERRIDE_VALUE = "vccorlib120_app,msvcp120_app,msvcr120_app,vcamp120_app,vcomp120_app=n,b"
IMAGE_FILE_MACHINE_I386 = 0x014C


def pe_machine(data):
    """Return PE COFF machine or None if data is not a PE image."""
    if len(data) < 0x40 or data[:2] != b"MZ":
        return None
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if e_lfanew + 24 > len(data) or data[e_lfanew:e_lfanew + 4] != b"PE\0\0":
        return None
    return struct.unpack_from("<H", data, e_lfanew + 4)[0]


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def find_payloads(zf):
    found = {}
    lower = {}
    for info in zf.infolist():
        if info.is_dir():
            continue
        base = info.filename.replace("\\", "/").rsplit("/", 1)[-1].lower()
        if base in EXPECTED:
            if base in lower:
                raise SystemExit("error: appx contains more than one %s (%s, %s)" %
                                 (base, lower[base], info.filename))
            lower[base] = info.filename
            found[base] = info
    missing = [n for n in EXPECTED if n not in found]
    if missing:
        raise SystemExit("error: appx is missing expected VCLibs DLL(s): %s" % ", ".join(missing))
    return found


def check_pe(name, data):
    machine = pe_machine(data)
    if machine is None:
        raise SystemExit("error: %s is not a PE image" % name)
    if machine != IMAGE_FILE_MACHINE_I386:
        raise SystemExit("error: %s is not i386 (machine=0x%04x); need the x86 VCLibs package" %
                         (name, machine))


def cmd_check(dest):
    missing, bad, ok = [], [], []
    for name in EXPECTED:
        path = os.path.join(dest, name)
        if not os.path.isfile(path):
            missing.append(name)
            continue
        data = open(path, "rb").read()
        try:
            check_pe(name, data)
            ok.append((name, len(data), sha256(data)))
        except SystemExit as e:
            bad.append("%s: %s" % (name, e))
    print("VCLibs 12 x86 check in %s:" % dest)
    for name, size, digest in ok:
        print("  ok      %-22s %8d bytes  sha256=%s" % (name, size, digest))
    for name in missing:
        print("  missing %s" % name)
    for item in bad:
        print("  bad     %s" % item)
    if missing or bad:
        return 1
    print("All %d VCLibs 12 x86 DLLs are present and i386." % len(EXPECTED))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--appx", help="private Microsoft VCLibs 12.0 x86 .appx path (never committed)")
    ap.add_argument("--dest", required=True,
                    help="destination folder (e.g. <prefix>/drive_c/Games/Asphalt8)")
    ap.add_argument("--dry-run", action="store_true", help="list what would be extracted without writing")
    ap.add_argument("--force", action="store_true", help="overwrite existing DLLs in --dest")
    ap.add_argument("--check-only", action="store_true", help="only verify the five DLLs already in --dest")
    args = ap.parse_args()

    if args.check_only:
        if not os.path.isdir(args.dest):
            raise SystemExit("error: destination directory does not exist: %s" % args.dest)
        return cmd_check(args.dest)
    if not args.appx:
        ap.error("--appx is required unless --check-only is used")
    if not os.path.isfile(args.appx):
        raise SystemExit("error: VCLibs appx not found: %s" % args.appx)
    if not zipfile.is_zipfile(args.appx):
        raise SystemExit("error: not a zip/.appx file: %s" % args.appx)

    with zipfile.ZipFile(args.appx) as zf:
        found = find_payloads(zf)
        payload = {}
        for name in EXPECTED:
            data = zf.read(found[name])
            check_pe(name, data)
            payload[name] = data

    existing = [n for n in EXPECTED if os.path.exists(os.path.join(args.dest, n))]
    if existing and not args.force and not args.dry_run:
        raise SystemExit("error: destination already has %s (use --force to overwrite)" % ", ".join(existing))

    print("source: private VCLibs appx (%d DLLs, all i386)" % len(EXPECTED))
    print("destination: %s" % args.dest)
    for name in EXPECTED:
        data = payload[name]
        action = "exists" if name in existing else "extract"
        print("  %-7s %-22s %8d bytes  sha256=%s" % (action, name, len(data), sha256(data)))
    print("")
    print("Per-game EmuPC config line (GameConfigs/eb06f6c1326a1843.cfg):")
    print("  env.WINEDLLOVERRIDES = %s" % OVERRIDE_VALUE)

    if args.dry_run:
        print("dry-run: nothing written")
        return 0

    os.makedirs(args.dest, exist_ok=True)
    for name in EXPECTED:
        dst = os.path.join(args.dest, name)
        tmp = dst + ".tmp"
        with open(tmp, "wb") as f:
            f.write(payload[name])
        os.replace(tmp, dst)
    return cmd_check(args.dest)


if __name__ == "__main__":
    sys.exit(main())
