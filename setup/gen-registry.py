#!/usr/bin/env python3
"""Generate the global WinRT ActivatableClassId registry for the EmuPC UWP port.

The output is a REGEDIT4 .reg file with both 64-bit and 32-bit (Wow6432Node)
HKLM views for every runtime class declared by the whitelisted i386 Wine PE
modules, plus classes their DllGetActivationFactory() explicitly handles.

Only public WinRT class/DLL metadata is emitted. No game files, binaries,
saves, device data or local paths are read or written by this script.

Usage:
    python3 setup/gen-registry.py --pogue-tree <wine-pogue-source-tree>
    python3 setup/gen-registry.py --pogue-tree <tree> --prefix-reg <system.reg>
    python3 setup/gen-registry.py --pogue-tree <tree> --output <file.reg>

The wine-pogue tree may be either the patched Wine source tree used by the
wine-pogue project (dlls/windows.ui.xaml/classes.idl, ...) or a copy of it.
"""

import argparse
import glob
import json
import os
import re
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
DEFAULT_OUTPUT = os.path.join(SCRIPT_DIR, "asphalt8-winrt-classes.reg")

# Whitelisted i386 modules that provide global WinRT activatable classes.
# (module directory under dlls/, DLL file name in i386-windows / syswow64).
# uwpweb and the rebuilt non-WinRT modules (combase, kernelbase, shcore,
# bcrypt, msxml3, xaudio2_8, d2d1, d3dcompiler_47) register no WinRT runtime
# classes here.
MODULES = [
    ("twinapi.appcore", "twinapi.appcore.dll"),
    ("windows.ui.xaml", "windows.ui.xaml.dll"),
    ("windows.ui", "windows.ui.dll"),
    ("windows.storage.applicationdata", "windows.storage.applicationdata.dll"),
    ("windows.storage", "windows.storage.dll"),
    ("windows.applicationmodel", "windows.applicationmodel.dll"),
    ("windows.web", "windows.web.dll"),
    ("wpnapps", "wpnapps.dll"),
    ("wintypes", "wintypes.dll"),
    ("cryptowinrt", "cryptowinrt.dll"),
    ("microsoft.xbox", "microsoft.xbox.dll"),
    ("geolocation", "geolocation.dll"),
    ("threadpoolwinrt", "threadpoolwinrt.dll"),
    ("windows.system.profile.systemid", "windows.system.profile.systemid.dll"),
    ("windows.security.authentication.onlineid", "windows.security.authentication.onlineid.dll"),
    ("windows.security.credentials.ui.userconsentverifier",
     "windows.security.credentials.ui.userconsentverifier.dll"),
    ("windows.ui.core.textinput", "windows.ui.core.textinput.dll"),
    ("windows.devices.enumeration", "windows.devices.enumeration.dll"),
    ("windows.globalization", "windows.globalization.dll"),
    ("windows.graphics", "windows.graphics.dll"),
    ("windows.networking", "windows.networking.dll"),
    ("windows.networking.connectivity", "windows.networking.connectivity.dll"),
    ("windows.networking.hostname", "windows.networking.hostname.dll"),
    ("windows.media", "windows.media.dll"),
    ("windows.media.devices", "windows.media.devices.dll"),
    ("windows.media.mediacontrol", "windows.media.mediacontrol.dll"),
    ("windows.media.playback.mediaplayer", "windows.media.playback.mediaplayer.dll"),
]

# Explicit ownership decisions for classes claimed by more than one module
# in upstream sources / reference prefixes. These follow wine-pogue's own
# registry handling and the final consensus:
#   - CoreWindow: twinapi.appcore implements it; windows.ui's stale registration
#     must be superseded.
#   - ApiInformation: wine-pogue's combase resolves it to twinapi.appcore.
#   - DisplayInformation: wine-pogue's windows.graphics classes.idl says
#     "DisplayInformation is registered by twinapi.appcore, which implements it".
#   - TimedTextSource: implemented by mediaplayer.
#   - AsymmetricAlgorithmNames: implemented by cryptowinrt.
OVERRIDES = {
    "Windows.UI.Core.CoreWindow": "twinapi.appcore.dll",
    "Windows.Foundation.Metadata.ApiInformation": "twinapi.appcore.dll",
    "Windows.Graphics.Display.DisplayInformation": "twinapi.appcore.dll",
    "Windows.Media.Core.TimedTextSource": "windows.media.playback.mediaplayer.dll",
    "Windows.Security.Cryptography.Core.AsymmetricAlgorithmNames": "cryptowinrt.dll",
}

VIEWS = (
    r"HKEY_LOCAL_MACHINE\Software\Microsoft\WindowsRuntime\ActivatableClassId",
    r"HKEY_LOCAL_MACHINE\Software\Wow6432Node\Microsoft\WindowsRuntime\ActivatableClassId",
)
DLL_PATH_FMT = r"C:\windows\system32\%s"

CLASS_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*(\.[A-Za-z_][A-Za-z0-9_]*)+$")


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    return text


TOKEN_RE = re.compile(
    r'/\*.*?\*/|//[^\n]*|[A-Za-z_][A-Za-z0-9_]*|[0-9]+(?:\.[0-9]+)?|"[^"]*"|[{}\[\]();,=<>.*:+/-]',
    re.S,
)


def tokenize(text):
    out = []
    for m in TOKEN_RE.finditer(text):
        tok = m.group(0)
        if tok.startswith("/*") or tok.startswith("//") or tok.isspace():
            continue
        out.append(tok)
    return out


def parse_idl(path):
    """Return [{'name': full.class.Name, 'attrs': str, 'has': bool}] for one IDL."""
    text = strip_comments(open(path, encoding="utf-8", errors="replace").read())
    toks = tokenize(text)
    n = len(toks)
    stack = []  # ('ns', name) / ('class', None) / ('other', None)
    pending_attrs = []
    attr_buf = []
    attr_depth = 0
    classes = []
    last_decl = None

    def ns_prefix():
        return ".".join(x[1] for x in stack if x[0] == "ns")

    def in_class():
        return any(x[0] == "class" for x in stack)

    i = 0
    while i < n:
        tok = toks[i]
        if attr_depth > 0:
            if tok == "[":
                attr_depth += 1
                attr_buf.append(tok)
            elif tok == "]":
                attr_depth -= 1
                attr_buf.append(tok)
                if attr_depth == 0:
                    if not in_class():
                        pending_attrs.append(" ".join(attr_buf))
                    attr_buf = []
            else:
                attr_buf.append(tok)
            i += 1
            continue

        if tok == "[":
            if not in_class():
                attr_depth = 1
                attr_buf = ["["]
            i += 1
            continue

        if tok == "namespace" and not in_class():
            j = i + 1
            parts = []
            while j < n and toks[j] != "{":
                parts.append(toks[j])
                j += 1
            if j < n and toks[j] == "{":
                stack.append(("ns", "".join(parts)))
                i = j + 1
            else:
                i = j
            continue

        if tok == "{":
            if last_decl == "runtimeclass":
                stack.append(("class", None))
            else:
                stack.append(("other", None))
            last_decl = None
            i += 1
            continue

        if tok == "}":
            if stack:
                stack.pop()
            i += 1
            continue

        if tok == "runtimeclass" and not in_class():
            name = toks[i + 1] if i + 1 < n else ""
            if re.match(r"^[A-Za-z_][A-Za-z0-9_]*$", name):
                prefix = ns_prefix()
                full = (prefix + "." if prefix else "") + name
                attrs = " ".join(pending_attrs)
                low = attrs.lower()
                has = any(k in low for k in ("activatable", "static", "composable"))
                classes.append({"name": full, "attrs": attrs, "has": has})
                pending_attrs = []
                last_decl = "runtimeclass"
                i += 2
                continue

        if not in_class():
            if tok in ("interface", "enum", "struct", "delegate", "typedef", "coclass",
                       "union", "apicontract", "contract"):
                pending_attrs = []
                last_decl = None
            elif tok == ";":
                last_decl = None
        i += 1
    return classes


def extract_factory_names(tree, module):
    """Classes explicitly handled by the module's DllGetActivationFactory()."""
    names = set()
    macro_tokens = set()
    files = [f for f in glob.glob(os.path.join(tree, "dlls", module, "*.c"))
             if "/tests/" not in f.replace("\\", "/")]
    for path in files:
        try:
            text = open(path, encoding="utf-8", errors="replace").read()
        except OSError:
            continue
        m = re.search(r"HRESULT\s+WINAPI\s+DllGetActivationFactory\s*\([^)]*\)\s*\{", text)
        if not m:
            continue
        start = m.end() - 1
        depth = 0
        in_str = False
        esc = False
        end = len(text)
        for idx in range(start, len(text)):
            ch = text[idx]
            if in_str:
                if esc:
                    esc = False
                elif ch == "\\":
                    esc = True
                elif ch == '"':
                    in_str = False
                continue
            if ch == '"':
                in_str = True
                continue
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    end = idx + 1
                    break
        body = strip_comments(text[start:end])
        for lit in re.findall(r'L"((?:\\.|[^"\\])*)"', body):
            s = lit.replace('\\"', '"').replace("\\\\", "\\")
            if CLASS_RE.match(s) and not s.endswith("."):
                names.add(s)
        macro_tokens.update(re.findall(r"\bRuntimeClass_[A-Za-z0-9_]+", body))
    return names, macro_tokens


def collect_all_include_classes(tree):
    names = set()
    for path in glob.glob(os.path.join(tree, "include", "*.idl")):
        for c in parse_idl(path):
            names.add(c["name"])
    return names


def decode_macros(tokens, known_names):
    by_macro = {}
    for name in known_names:
        by_macro.setdefault("RuntimeClass_" + name.replace(".", "_"), name)
    out, unknown = set(), set()
    for tok in tokens:
        if tok in by_macro:
            out.add(by_macro[tok])
        else:
            unknown.add(tok)
    return out, unknown


def extract_xbox_names(tree, module):
    names = set()
    for path in glob.glob(os.path.join(tree, "dlls", module, "*.c")):
        text = strip_comments(open(path, encoding="utf-8", errors="replace").read())
        for s in re.findall(r'L"(Microsoft\.Xbox\.[A-Za-z0-9_.]+)"', text):
            if CLASS_RE.match(s):
                names.add(s)
    return names


def read_prefix_registry(path):
    """Return {class_name: dllpath} from a Wine system.reg or REGEDIT4 file."""
    cur = None
    out = {}
    key_re = re.compile(r"^\[([^\]]+)\]")
    val_re = re.compile(r'^"DllPath"\s*=\s*"(.*)"\s*$')
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.rstrip("\r\n")
            m = key_re.match(line)
            if m:
                key = m.group(1).replace("\\\\", "\\")
                cur = key if "ActivatableClassId\\" in key else None
                continue
            if cur:
                m = val_re.match(line.strip())
                if m:
                    cls = cur.rsplit("ActivatableClassId\\", 1)[1]
                    dll = m.group(1).replace("\\\\", "\\")
                    out[cls] = dll
    return out


def build_classes(tree, prefix_reg=None):
    warnings = []
    notes = []
    known_ids = collect_all_include_classes(tree)
    for module, _dll in MODULES:
        idl = os.path.join(tree, "dlls", module, "classes.idl")
        if os.path.exists(idl):
            for c in parse_idl(idl):
                known_ids.add(c["name"])

    claims = {}  # class -> set(dlls)
    origins = {}  # (class, dll) -> set of origins

    def claim(cls, dll, origin):
        claims.setdefault(cls, set()).add(dll)
        origins.setdefault((cls, dll), set()).add(origin)

    for module, dll in MODULES:
        idl = os.path.join(tree, "dlls", module, "classes.idl")
        if os.path.exists(idl):
            for c in parse_idl(idl):
                if CLASS_RE.match(c["name"]):
                    claim(c["name"], dll, "idl")
        if module == "microsoft.xbox":
            for name in extract_xbox_names(tree, module):
                claim(name, dll, "xbox")
            continue
        lits, macros = extract_factory_names(tree, module)
        mapped, unknown = decode_macros(macros, known_ids)
        if unknown:
            warnings.append("%s: unresolved RuntimeClass macros: %s" % (module, ", ".join(sorted(unknown))))
        for name in sorted(lits | mapped):
            if CLASS_RE.match(name):
                claim(name, dll, "factory")

    if prefix_reg:
        whitelist_by_dll = {dll.lower(): dll for _m, dll in MODULES}
        for cls, dllpath in read_prefix_registry(prefix_reg).items():
            base = dllpath.replace("/", "\\").rsplit("\\", 1)[-1].lower()
            if base in whitelist_by_dll and CLASS_RE.match(cls):
                claim(cls, whitelist_by_dll[base], "prefix")

    # Resolve ownership.
    resolved = {}
    for cls in sorted(claims):
        owners = set(claims[cls])
        if cls in OVERRIDES:
            resolved[cls] = OVERRIDES[cls]
            losers = owners - {OVERRIDES[cls]}
            if losers:
                notes.append("%s: override -> %s (superseded %s)" %
                             (cls, OVERRIDES[cls], ", ".join(sorted(losers))))
        elif len(owners) == 1:
            resolved[cls] = next(iter(owners))
        else:
            # Deterministic precedence: explicit factory implementation first,
            # then the lexicographically first DLL; never silently lose a claim.
            with_factory = [d for d in owners if "factory" in origins.get((cls, d), set())]
            if len(with_factory) == 1:
                resolved[cls] = with_factory[0]
            else:
                resolved[cls] = sorted(owners)[0]
                warnings.append("%s: unresolved multi-DLL claim %s -> chose %s (add an override if wrong)" %
                                (cls, sorted(owners), resolved[cls]))

    # Hard invariants.
    if resolved.get("Windows.UI.Core.CoreWindow") != "twinapi.appcore.dll":
        warnings.append("CoreWindow is not mapped to twinapi.appcore.dll")
    return resolved, warnings, notes, origins


def write_reg(path, resolved):
    lines = [
        "REGEDIT4",
        "",
        "; Asphalt 8 Gold Edition (EmuPC UWP port) - global WinRT activatable classes.",
        "; Generated by setup/gen-registry.py from wine-pogue source metadata (public class",
        "; metadata only; no game files, binaries, saves, or device-specific data).",
        "; Both HKLM views are written: the 32-bit game reads the Wow6432Node view.",
        "; DllPath is C:\\windows\\system32\\<dll>; Wine's WoW64 redirects the 32-bit",
        "; process to syswow64. Windows.UI.Core.CoreWindow is mapped only to",
        "; twinapi.appcore.dll (never windows.ui.dll).",
        ";",
        "; Classes: %d  Views: 2  Keys: %d" % (len(resolved), len(resolved) * 2),
        "",
    ]
    for cls in sorted(resolved, key=lambda s: s.lower()):
        dll = resolved[cls]
        dllpath = DLL_PATH_FMT % dll
        if cls == "Windows.UI.Core.CoreWindow":
            lines.append("; CoreWindow is owned only by twinapi.appcore.dll (remove/supersede windows.ui.dll)")
        for view in VIEWS:
            lines.append("[%s\\%s]" % (view, cls))
            lines.append('"DllPath"="%s"' % dllpath.replace("\\", "\\\\"))
            lines.append("")
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write("\r\n".join(lines) + "\r\n")


def summary(resolved):
    counts = {}
    for dll in resolved.values():
        counts[dll] = counts.get(dll, 0) + 1
    return {
        "classes": len(resolved),
        "keys": len(resolved) * 2,
        "by_dll": dict(sorted(counts.items())),
        "corewindow": {
            "count": sum(1 for c in resolved if c == "Windows.UI.Core.CoreWindow") * 2,
            "dll": resolved.get("Windows.UI.Core.CoreWindow"),
        },
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--pogue-tree", required=True,
                    help="wine-pogue / patched Wine source tree containing dlls/ and include/")
    ap.add_argument("--prefix-reg", help="optional Wine system.reg (or REGEDIT4) for reference/extra classes")
    ap.add_argument("--output", default=DEFAULT_OUTPUT, help="output REGEDIT4 .reg file")
    ap.add_argument("--summary-json", action="store_true", help="print JSON summary instead of text")
    ap.add_argument("--strict", action="store_true", help="fail if any warning is produced")
    args = ap.parse_args()

    tree = os.path.abspath(args.pogue_tree)
    if not os.path.isdir(os.path.join(tree, "dlls")):
        sys.exit("error: --pogue-tree must point at a Wine source tree with dlls/")
    resolved, warnings, notes, origins = build_classes(tree, args.prefix_reg)
    if not resolved:
        sys.exit("error: no WinRT classes found; is --pogue-tree a wine-pogue source tree?")

    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    write_reg(args.output, resolved)
    summ = summary(resolved)
    summ["warnings"] = warnings
    summ["notes"] = notes
    if args.summary_json:
        print(json.dumps(summ, indent=2, sort_keys=True))
    else:
        print("wrote %s: %d classes, %d keys (%d per view)" %
              (args.output, summ["classes"], summ["keys"], summ["classes"]))
        print("CoreWindow: %s -> %s (%d keys)" %
              ("Windows.UI.Core.CoreWindow", summ["corewindow"]["dll"], summ["corewindow"]["count"]))
        for dll, n in summ["by_dll"].items():
            print("  %-55s %4d" % (dll, n))
        for n in notes:
            print("note: " + n)
        for w in warnings:
            print("warning: " + w, file=sys.stderr)
    if args.strict and warnings:
        sys.exit(1)


if __name__ == "__main__":
    main()
