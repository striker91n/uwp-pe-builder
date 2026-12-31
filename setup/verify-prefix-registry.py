#!/usr/bin/env python3
"""Verify that a prefix's system.reg has the expected WinRT class registry.

    python3 setup/verify-prefix-registry.py --prefix /path/to/wine-prefix
    python3 setup/verify-prefix-registry.py --system-reg /path/to/system.reg
    python3 setup/verify-prefix-registry.py --prefix ... --json

Checks:
  - both HKLM views have every class from asphalt8-winrt-classes.reg
  - each class DllPath matches the expected C:\\windows\\system32\\<dll>
  - Windows.UI.Core.CoreWindow appears exactly twice (one per view), both
    pointing to twinapi.appcore.dll, and never to windows.ui.dll
  - no duplicate ActivatableClassId blocks for generated classes

Intended to be run on the host against a copy of the prefix, or on any
system.reg readable on the host. Read-only; exits 0 on pass, 1 on failure.
"""

import argparse
import json
import os
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True  # avoid __pycache__ with local paths inside the repo
sys.path.insert(0, SCRIPT_DIR)

import registry_common as rc  # noqa: E402

DEFAULT_REG = os.path.join(SCRIPT_DIR, "asphalt8-winrt-classes.reg")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--prefix", help="prefix directory containing system.reg")
    ap.add_argument("--system-reg", help="path to a system.reg (alternative to --prefix)")
    ap.add_argument("--registry", default=DEFAULT_REG, help="generated REGEDIT4 registry file")
    ap.add_argument("--json", action="store_true", help="print machine-readable JSON")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    if args.system_reg:
        path = args.system_reg
    elif args.prefix:
        path = os.path.join(args.prefix, "system.reg")
    else:
        ap.error("--prefix or --system-reg is required")
    if not os.path.isfile(path):
        print("FAIL: %s not found" % path, file=sys.stderr)
        return 1

    try:
        generated, reg_warnings = rc.load_generated_reg(args.registry)
    except ValueError as e:
        print("FAIL: generated registry invalid: %s" % e, file=sys.stderr)
        return 1
    text = open(path, "rb").read().decode("utf-8", errors="surrogateescape")
    _preamble, blocks, _eol = rc.parse_wine_registry(text)
    result = rc.validate_generated_against_system_reg(generated, blocks)
    result["registry_file"] = os.path.basename(args.registry)
    result["registry_warnings"] = reg_warnings
    result["class_count"] = len(generated["global"])
    result["system_reg"] = path
    result["prefix"] = os.path.basename(os.path.dirname(os.path.abspath(path)))

    # Report additional useful facts about generated/whitelisted classes.
    extra_wow = 0
    for b in blocks:
        if b.key and b.key.lower().startswith(rc.VIEW_PREFIXES["wow"].lower() + "\\"):
            extra_wow += 1
    result["activatable_blocks_wow"] = extra_wow

    if args.json:
        print(json.dumps(result, indent=2, sort_keys=True))
    elif not args.quiet:
        status = "VERIFY_OK" if result["ok"] else "VERIFY_FAIL"
        print("%s: %s view(s): %d/%d generated class keys present; CoreWindow blocks=%d (%s)" % (
            status, os.path.basename(path), result["present"], result["expected"],
            result["corewindow_blocks"], "ok" if result["corewindow_ok"] else "BAD"))
        for p in result["problems"]:
            print("  - " + p)
        for w in reg_warnings:
            print("  registry warning: " + w)
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
