#!/usr/bin/env python3
"""Self-check for the public setup artifacts in overlay/setup/.

Verifies invariants that can be checked without the game, a build, or a
device:
  - asphalt8-winrt-classes.reg: REGEDIT4, both HKLM views, 1797 classes,
    3594 keys, CoreWindow only -> twinapi.appcore.dll, no duplicates
  - uwp-GAMELOFTSA.Asphalt8AirborneGoldEdition.components: expected 15
    Facebook/Vungle classes, metadata only
  - GameConfigs templates: key hash, native VCLibs override, no 64-bit-only
    memory flags active, mod env only in the .mod template
  - Python syntax and public-release hygiene (no local absolute home paths,
    no binary/game/VCLibs artifacts under setup/)
  - TESTPLAN.md covers M0-M8 and the 19 toggle names
Exit 0 on pass, 1 on any failure.
"""

import fnmatch
import os
import re
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True  # keep __pycache__ (which embeds local paths) out of the repo
sys.path.insert(0, SCRIPT_DIR)
import registry_common as rc  # noqa: E402

REG = os.path.join(SCRIPT_DIR, "asphalt8-winrt-classes.reg")
COMPONENTS = os.path.join(SCRIPT_DIR, "uwp-GAMELOFTSA.Asphalt8AirborneGoldEdition.components")
CONFIGS = os.path.join(SCRIPT_DIR, "gameconfigs")
EXPECTED_CLASSES = 1797
OVERRIDE = "vccorlib120_app,msvcp120_app,msvcr120_app,vcamp120_app,vcomp120_app=n,b"
TOGGLES = [
    "Set Credits", "Free Buy Credit Vehicles", "Money Mod (Tokens to Credits)",
    "Unlimited Mastery Rewards", "Free Boosters (no consumption)", "Try All Vehicles",
    "Max All Cars (temporary)", "Pro All Cars (temporary)", "Unlock R&D Labs",
    "Unlock All Seasons", "Unlock Moto Blitz", "Unlimited Nitro", "Unlimited Drift",
    "Unlimited Speed", "No Crash", "Safe Crash", "No Traffic", "Ghost Vehicle",
    "Career Finish",
]
# Public-release scanner patterns (generic; no household strings embedded).
PRIVATE_PATH_PATTERNS = [
    re.compile(r"/(?:home|Users)/[A-Za-z0-9_.-]+"),
    re.compile(r"[A-Za-z]:\\\\?Users\\\\?[A-Za-z0-9_.-]+"),
]
FORBIDDEN_64BIT_KEYS = [
    "pool-split", "MADEIRA_X64_IMAGE_NOCOPY", "MADEIRA_POOL_LOW", "SC_PA_POOLS",
    "RDR2_VA_HOLD", "oversize-reserve", "MADEIRA_POOL_HEAD", "POOL_IMAGES",
]


def fnv1a64(s):
    h = 0xCBF29CE484222325
    for b in s.encode():
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return "%016x" % h


def active_lines(text):
    out = []
    for raw in text.splitlines():
        line = raw.strip()
        if line and not line.startswith("#"):
            out.append(line)
    return out


def main():
    failures = []
    checks = []

    def ok(msg):
        checks.append(msg)

    def bad(msg):
        failures.append(msg)

    # 1. Registry data.
    try:
        generated, warn = rc.load_generated_reg(REG)
        n = len(generated["global"])
        if n != EXPECTED_CLASSES:
            bad("registry class count %d != %d" % (n, EXPECTED_CLASSES))
        else:
            ok("registry: %d classes, %d keys (both HKLM views)" % (n, n * 2))
        if warn:
            bad("registry parser warnings: %s" % warn)
        reg_text = open(REG, encoding="utf-8").read()
        if not reg_text.startswith("REGEDIT4"):
            bad("registry: missing REGEDIT4 header")
        keys = re.findall(r"^\[([^\]]+)\]$", reg_text.replace("\r\n", "\n"), re.M)
        if len(keys) != n * 2 or len(set(k.lower() for k in keys)) != n * 2:
            bad("registry: key count/uniqueness mismatch (%d keys)" % len(keys))
        cw = [k for k in keys if k.lower().endswith("\\activatableclassid\\windows.ui.core.corewindow")]
        if len(cw) != 2:
            bad("registry: expected 2 CoreWindow keys, found %d" % len(cw))
        for view_name, view_prefix in rc.VIEW_PREFIXES.items():
            for cls, dll in generated[view_name].items():
                if cls.lower() == rc.COREWINDOW.lower() and rc.dll_basename(dll) != rc.COREWINDOW_OWNER:
                    bad("registry: CoreWindow maps to %s in %s view" % (dll, view_name))
            ui = [c for c, d in generated[view_name].items() if rc.dll_basename(d) == "windows.ui.dll"]
            if any(c.lower() == rc.COREWINDOW.lower() for c in ui):
                bad("registry: CoreWindow maps to windows.ui.dll")
        # Ensure generated data covers the game's required classes.
        required = [
            "Windows.UI.Core.CoreWindow", "Windows.UI.Xaml.Application", "Windows.UI.Xaml.Window",
            "Windows.UI.Xaml.Controls.Page", "Windows.UI.Xaml.Controls.SwapChainPanel",
            "Windows.UI.Xaml.Controls.Grid", "Windows.UI.Xaml.Controls.ProgressRing",
            "Windows.UI.Xaml.Controls.MediaElement", "Windows.UI.Xaml.Controls.WebView",
            "Windows.UI.Xaml.Controls.TextBox", "Windows.UI.Xaml.Media.Imaging.BitmapImage",
            "Windows.UI.Xaml.Media.Animation.Storyboard", "Windows.UI.Xaml.Input.InputScope",
            "Windows.ApplicationModel.Core.CoreApplication", "Windows.ApplicationModel.Store.CurrentApp",
            "Windows.Storage.ApplicationData", "Windows.Security.Credentials.PasswordVault",
            "Windows.Security.Cryptography.Core.CryptographicEngine",
            "Windows.Security.Cryptography.Core.SymmetricKeyAlgorithmProvider",
            "Microsoft.Xbox.User", "Microsoft.Xbox.XboxLIVEService",
            "Microsoft.Xbox.Leaderboards.LeaderboardService",
        ]
        missing = [c for c in required if c not in generated["global"]]
        if missing:
            bad("registry: missing required classes: %s" % ", ".join(missing))
        else:
            ok("registry: required game classes present; CoreWindow only -> twinapi.appcore.dll")
    except Exception as e:  # noqa: BLE001
        bad("registry: %s" % e)

    # 2. Components metadata.
    try:
        comp_text = open(COMPONENTS, encoding="utf-8").read()
        comp_classes = re.findall(r"^class (\S+)", comp_text, re.M)
        expected_comp = {
            "FacebookRuntimeComponent.FacebookWebView", "FacebookRuntimeComponent.FacebookHelper",
            "FacebookRuntimeComponent.MsnHelper", "VungleSDK.DiagnosticLogEvent",
            "VungleSDK.AdConfig", "VungleSDK.AdEventArgs", "VungleSDK.AdPlacementConfig",
            "VungleSDK.AdPlayableEventArgs", "VungleSDK.UI.VungleAdControl",
            "VungleSDK.AdViewEventArgs", "VungleSDK.ConfigEventArgs", "VungleSDK.AdFactory",
            "VungleSDK.AdEndEventArgs", "VungleSDK.VungleSDKConfig", "VungleSDK.VungleAd",
        }
        if set(comp_classes) != expected_comp:
            bad("components: unexpected class set (%d classes)" % len(comp_classes))
        else:
            ok("components: 15 Facebook/Vungle managed class descriptions present")
        if "wine-pogue managed components" not in comp_text.splitlines()[0]:
            bad("components: missing wine-pogue header")
    except Exception as e:  # noqa: BLE001
        bad("components: %s" % e)

    # 3. GameConfigs templates.
    key = fnv1a64(r"c:\games\asphalt8\asphalt8.exe")
    if key != "eb06f6c1326a1843":
        bad("gameconfigs: key hash self-check failed")
    base_path = os.path.join(CONFIGS, key + ".cfg")
    mod_path = os.path.join(CONFIGS, key + ".mod.cfg")
    dbg_path = os.path.join(CONFIGS, key + ".m1m2-debug.cfg")
    for p in (base_path, mod_path, dbg_path):
        if not os.path.isfile(p):
            bad("gameconfigs: missing %s" % os.path.basename(p))
    if os.path.isfile(base_path):
        text = open(base_path, encoding="utf-8").read()
        al = active_lines(text)
        if not any(l.startswith("env.WINEDLLOVERRIDES") and l.split("=", 1)[1].strip() == OVERRIDE for l in al):
            bad("baseline config: VCLibs override line missing/incorrect")
        if any("MADEIRA_INPROC_DLL" in l or "A8MOD_SELFTEST" in l or "MADEIRA_TOUCH_MOUSE" in l for l in al):
            bad("baseline config: mod env should be commented out")
        for badkey in FORBIDDEN_64BIT_KEYS:
            if any(badkey in l for l in al):
                bad("baseline config: forbidden 64-bit-only key active: %s" % badkey)
        ok("gameconfigs: baseline key %s.cfg has native VCLibs override, no 64-bit-only flags" % key)
    if os.path.isfile(mod_path):
        al = active_lines(open(mod_path, encoding="utf-8").read())
        if "env.MADEIRA_INPROC_DLL = Asphalt8ModMenu.dll" not in al:
            bad("mod config: MADEIRA_INPROC_DLL line missing")
        if "env.MADEIRA_TOUCH_MOUSE = 1" not in al:
            bad("mod config: MADEIRA_TOUCH_MOUSE line missing")
        if any(l.startswith("env.A8MOD_SELFTEST") for l in al):
            bad("mod config: A8MOD_SELFTEST must stay commented for normal launches")
        if not any(l.startswith("env.WINEDLLOVERRIDES") and l.split("=", 1)[1].strip() == OVERRIDE for l in al):
            bad("mod config: VCLibs override missing")
        ok("gameconfigs: mod template has MADEIRA_INPROC_DLL/MADEIRA_TOUCH_MOUSE, selftest commented")

    # 4. Syntax of Python files.
    import ast
    for path in sorted(os.listdir(SCRIPT_DIR)):
        if path.endswith(".py"):
            try:
                ast.parse(open(os.path.join(SCRIPT_DIR, path), encoding="utf-8").read(), filename=path)
            except SyntaxError as e:
                bad("python syntax %s: %s" % (path, e))

    # 5. Disallowed binaries or game/VCLibs files under setup/.
    banned_globs = ["*.dll", "*.exe", "*.appx", "*.msix", "*.ipa", "*.so", "*.dylib", "*.png",
                    "*.jpg", "*.dat", "*.save", "*.log", "*.vhd", "*.jpeg"]
    for root, _dirs, files in os.walk(SCRIPT_DIR):
        for name in files:
            low = name.lower()
            if any(fnmatch.fnmatch(low, g) for g in banned_globs):
                bad("disallowed binary/log file under setup/: %s" % os.path.relpath(os.path.join(root, name), SCRIPT_DIR))
            if low in {d.lower() for d in ["vccorlib120_app.dll", "msvcp120_app.dll", "msvcr120_app.dll"]}:
                bad("Microsoft VCLibs file present under setup/: %s" % name)

    # 6. Public-release path hygiene across setup files.
    text_exts = (".py", ".md", ".reg", ".cfg", ".components", ".txt", ".sh")
    for root, _dirs, files in os.walk(SCRIPT_DIR):
        for name in files:
            if not name.lower().endswith(text_exts):
                continue
            path = os.path.join(root, name)
            try:
                text = open(path, encoding="utf-8", errors="replace").read()
            except OSError:
                continue
            for pat in PRIVATE_PATH_PATTERNS:
                m = pat.search(text)
                if m:
                    bad("private-path pattern in %s (%s...)" % (os.path.relpath(path, SCRIPT_DIR), m.group(0)[:12]))

    # 7. TESTPLAN coverage.
    tp = os.path.join(SCRIPT_DIR, "TESTPLAN.md")
    if not os.path.isfile(tp):
        bad("TESTPLAN.md missing")
    else:
        t = open(tp, encoding="utf-8").read()
        missing_toggles = [x for x in TOGGLES if x not in t and x.replace(" (", " ").split(" (")[0] not in t]
        if missing_toggles:
            bad("TESTPLAN missing toggles: %s" % ", ".join(missing_toggles))
        for m in ("M0", "M1", "M2", "M3", "M4", "M5", "M6", "M7", "M8"):
            if re.search(r"\b%s\b" % m, t) is None:
                bad("TESTPLAN missing milestone %s" % m)
        if "rollback" not in t.lower():
            bad("TESTPLAN missing rollback section")
        ok("TESTPLAN covers milestones and toggle checklist")

    print("setup self-check: %d passed, %d failed" % (len(checks), len(failures)))
    for c in checks:
        print("  ok  " + c)
    for f in failures:
        print("  FAIL " + f)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
