#!/usr/bin/env python3
"""Functional gate on staged UWP i386 PE DLLs before artifact upload.

Catches silently-unpatched builds: required files, PE exports and embedded
strings proving the package-identity/manifest code was actually compiled in.
Uses the PE parser from verify_pe.py (same directory)."""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from verify_pe import PE, PEError  # noqa: E402
from check_imports import imports as pe_imports  # noqa: E402

REQUIRED_FILES = [
    "combase.dll", "kernelbase.dll", "shcore.dll", "msxml3.dll", "xaudio2_8.dll",
    "twinapi.appcore.dll", "windows.ui.xaml.dll", "windows.ui.dll",
    "windows.storage.applicationdata.dll", "windows.storage.dll",
    "windows.applicationmodel.dll", "windows.web.dll", "wpnapps.dll",
    "wintypes.dll", "cryptowinrt.dll", "microsoft.xbox.dll", "geolocation.dll",
    "threadpoolwinrt.dll", "windows.system.profile.systemid.dll",
    "windows.security.authentication.onlineid.dll",
    "windows.security.credentials.ui.userconsentverifier.dll",
    "windows.ui.core.textinput.dll", "windows.devices.enumeration.dll",
    "windows.globalization.dll", "windows.graphics.dll", "windows.networking.dll",
    "windows.networking.connectivity.dll", "windows.networking.hostname.dll",
    "windows.media.dll", "windows.media.devices.dll", "windows.media.mediacontrol.dll",
    "windows.media.playback.mediaplayer.dll", "uwpweb.dll", "bcrypt.dll",
]

# Strings that must exist in the compiled DLL as UTF-16LE (wide) or ASCII.
REQUIRED_STRINGS = {
    "combase.dll": [
        "InProcessServer",
        "ActivatableClassId",
        "Software\\Wine\\WindowsRuntime\\Packages\\",
        "AppxManifest.xml",
        "microsoft.xbox.dll",
        "wpnapps.dll",
    ],
    "kernelbase.dll": [
        "AppxManifest.xml",
    ],
}

REQUIRED_EXPORTS = {
    "combase.dll": [
        "RoFailFastWithErrorContext",
        "RoUnregisterForApartmentShutdown",
    ],
    "kernelbase.dll": [
        "GetCurrentPackageFamilyName",
        "GetCurrentPackageFullName",
        "GetCurrentPackageId",
        "GetCurrentPackageInfo",
        "GetCurrentPackagePath",
    ],
    "shcore.dll": [
        "CreateStreamOverRandomAccessStream",
        "CreateRandomAccessStreamOnFile",
    ],
    "wpnapps.dll": ["DllGetActivationFactory"],
    "microsoft.xbox.dll": ["DllGetActivationFactory"],
}

# Minimum sanity sizes (bytes) to catch accidentally shipping base stubs.
MIN_SIZE = {
    "windows.ui.xaml.dll": 1_000_000,
    "twinapi.appcore.dll": 1_000_000,
}


def has_string(data: bytes, text: str) -> bool:
    a = text.encode("ascii", "ignore")
    u = text.encode("utf-16le")
    return a in data or u in data


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--pe-dir", required=True, type=Path)
    args = ap.parse_args()
    errors = []
    d = args.pe_dir
    if not d.is_dir():
        print(f"ERROR: PE dir missing: {d.name}", file=sys.stderr)
        return 1
    for name in REQUIRED_FILES:
        p = d / name
        if not p.is_file():
            errors.append(f"missing required DLL: {name}")
    for name, minimum in MIN_SIZE.items():
        p = d / name
        if p.is_file() and p.stat().st_size < minimum:
            errors.append(f"{name}: size {p.stat().st_size} below expected patched size {minimum}")
    for name in sorted(set(list(REQUIRED_STRINGS) + list(REQUIRED_EXPORTS))):
        p = d / name
        if not p.is_file():
            continue
        data = p.read_bytes()
        try:
            pe = PE(data, name)
        except PEError as exc:
            errors.append(f"{name}: PE parse failed: {exc}")
            continue
        exports = pe.exports()
        for exp in REQUIRED_EXPORTS.get(name, []):
            if exp not in exports:
                errors.append(f"{name}: required export missing: {exp}")
        for s in REQUIRED_STRINGS.get(name, []):
            if not has_string(data, s):
                errors.append(f"{name}: required patched string missing: {s!r}")
        if name == "uwpweb.dll":
            if len(exports) < 20 or not any(e.startswith("uwpweb_") for e in exports):
                errors.append(f"uwpweb.dll: expected uwpweb_* stub exports, got {len(exports)}")
        if name == "twinapi.appcore.dll":
            try:
                if ("user32.dll", "InjectTouchInput") in set(pe_imports(str(p))):
                    errors.append("twinapi.appcore.dll: still imports user32!InjectTouchInput (pogue patch not applied)")
            except Exception as exc:
                errors.append(f"twinapi.appcore.dll: import table parse failed: {exc}")
    # log key evidence for CI (public-safe)
    for name in ("combase.dll", "kernelbase.dll", "shcore.dll"):
        p = d / name
        if p.is_file():
            data = p.read_bytes()
            try:
                pe = PE(data, name)
                print(f"gate {name}: size={len(data)} exports={len(pe.exports())} "
                      f"appx_manifest={has_string(data, 'AppxManifest.xml')} "
                      f"inproc_server={has_string(data, 'InProcessServer')} "
                      f"ro_fail_fast={'RoFailFastWithErrorContext' in pe.exports()}",
                      flush=True)
            except PEError:
                pass
    if errors:
        for e in errors:
            print(f"ERROR: {e}", file=sys.stderr)
        print(f"UWP PE gate FAILED: {len(errors)} issue(s)", file=sys.stderr)
        return 1
    print(f"UWP PE gate OK: {len(REQUIRED_FILES)} required files, required exports/strings present")
    return 0


if __name__ == "__main__":
    sys.exit(main())
