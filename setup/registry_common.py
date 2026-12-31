#!/usr/bin/env python3
"""Shared helpers for the Asphalt 8 / EmuPC WinRT registry setup scripts.

Public, neutral code only. No game files, Microsoft binaries, device data or
local paths are embedded here.
"""

import collections
import hashlib
import os
import re

VIEW_PREFIXES = {
    "global": r"Software\Microsoft\WindowsRuntime\ActivatableClassId",
    "wow": r"Software\Wow6432Node\Microsoft\WindowsRuntime\ActivatableClassId",
}

TARGET_DLLS = (
    "twinapi.appcore.dll",
    "windows.ui.xaml.dll",
    "windows.ui.dll",
    "windows.storage.applicationdata.dll",
    "windows.storage.dll",
    "windows.applicationmodel.dll",
    "windows.web.dll",
    "wpnapps.dll",
    "wintypes.dll",
    "cryptowinrt.dll",
    "microsoft.xbox.dll",
    "geolocation.dll",
    "threadpoolwinrt.dll",
    "windows.system.profile.systemid.dll",
    "windows.security.authentication.onlineid.dll",
    "windows.security.credentials.ui.userconsentverifier.dll",
    "windows.ui.core.textinput.dll",
    "windows.devices.enumeration.dll",
    "windows.globalization.dll",
    "windows.graphics.dll",
    "windows.networking.dll",
    "windows.networking.connectivity.dll",
    "windows.networking.hostname.dll",
    "windows.media.dll",
    "windows.media.devices.dll",
    "windows.media.mediacontrol.dll",
    "windows.media.playback.mediaplayer.dll",
)

# Classes whose registry mapping is deliberately changed from a stock prefix
# mapping. Any other changed mapping is treated as a conflict by the merge
# helper unless the existing target is another whitelisted module (e.g. a
# duplicate implementation that the generated data resolves).
DELIBERATE_OVERRIDES = {
    "Windows.UI.Core.CoreWindow",
    "Windows.Foundation.Metadata.ApiInformation",
    "Windows.Graphics.Display.DisplayInformation",
    "Windows.Media.Core.TimedTextSource",
    "Windows.Security.Cryptography.Core.AsymmetricAlgorithmNames",
}

COREWINDOW = "Windows.UI.Core.CoreWindow"
COREWINDOW_OWNER = "twinapi.appcore.dll"
COREWINDOW_FORBIDDEN_OWNER = "windows.ui.dll"

KEY_HEADER_RE = re.compile(r"^\[(.+?)\](?:\s+(\d+))?\s*$")
DLLPATH_LINE_RE = re.compile(r'^\s*"DllPath"\s*=\s*"(.*)"\s*$')


def unescape_reg_string(value):
    out = []
    i = 0
    while i < len(value):
        ch = value[i]
        if ch == "\\" and i + 1 < len(value):
            nxt = value[i + 1]
            if nxt in ('\\', '"'):
                out.append(nxt)
                i += 2
                continue
        out.append(ch)
        i += 1
    return "".join(out)


def escape_reg_string(value):
    return value.replace("\\", "\\\\").replace('"', '\\"')


def unescape_wine_key(key):
    """Wine system.reg key headers escape backslashes as \\\\ (one level)."""
    return key.replace("\\\\", "\\")


def escape_wine_key(key):
    return key.replace("\\", "\\\\")


def normalize_win_path(path):
    return path.replace("/", "\\").rstrip("\\").lower()


def dll_basename(path):
    return normalize_win_path(path).rsplit("\\", 1)[-1]


def expected_dllpath(dll):
    return "C:\\windows\\system32\\" + dll


def load_generated_reg(path):
    """Parse our REGEDIT4 file.

    Returns (classes, warnings) where classes maps view ('global'|'wow') to
    an ordered dict class_name -> dllpath. Raises ValueError on structural errors.
    """
    try:
        text = open(path, encoding="utf-8", errors="strict").read()
    except OSError as e:
        raise ValueError("cannot read registry file: %s" % e)
    lines = text.replace("\r\n", "\n").replace("\r", "\n").split("\n")
    if not lines or lines[0].strip() != "REGEDIT4":
        raise ValueError("not a REGEDIT4 registry file: %s" % path)
    classes = {"global": collections.OrderedDict(), "wow": collections.OrderedDict()}
    warnings = []
    cur_view = None
    cur_cls = None
    seen_headers = set()
    for lineno, raw in enumerate(lines[1:], 2):
        line = raw.strip()
        if not line or line.startswith(";") or line.startswith("#"):
            continue
        if line.startswith("[-"):
            raise ValueError("line %d: deletion entries are not expected in generated registry" % lineno)
        if line.startswith("["):
            m = KEY_HEADER_RE.match(line)
            if not m:
                raise ValueError("line %d: malformed key line" % lineno)
            key = m.group(1)
            cur_view = None
            cur_cls = None
            for view, prefix in VIEW_PREFIXES.items():
                full = "HKEY_LOCAL_MACHINE\\" + prefix + "\\"
                if key.lower().startswith(full.lower()):
                    cur_cls = key[len(full):]
                    cur_view = view
                    break
            if cur_view is None:
                raise ValueError("line %d: unexpected key outside both HKLM views" % lineno)
            if not cur_cls or "\\" in cur_cls:
                raise ValueError("line %d: malformed class name" % lineno)
            if (cur_view, cur_cls.lower()) in seen_headers:
                raise ValueError("line %d: duplicate key %s" % (lineno, cur_cls))
            seen_headers.add((cur_view, cur_cls.lower()))
            continue
        if line.startswith('"'):
            if cur_view is None:
                raise ValueError("line %d: value outside a key" % lineno)
            m = re.match(r'^"([^"]+)"\s*=\s*"(.*)"\s*$', line)
            if not m:
                raise ValueError("line %d: malformed value line" % lineno)
            name, val = m.group(1), unescape_reg_string(m.group(2))
            if name != "DllPath":
                warnings.append("unexpected value %r under %s" % (name, cur_cls))
                continue
            classes[cur_view][cur_cls] = val
    for view in ("global", "wow"):
        if not classes[view]:
            raise ValueError("registry has no entries for %s view" % view)
    if set(c.lower() for c in classes["global"]) != set(c.lower() for c in classes["wow"]):
        raise ValueError("the two HKLM views do not contain the same class names")
    # CoreWindow invariants inside the generated data.
    for view in ("global", "wow"):
        cw = [c for c in classes[view] if c.lower() == COREWINDOW.lower()]
        if len(cw) != 1:
            raise ValueError("%s view must contain CoreWindow exactly once" % view)
        if dll_basename(classes[view][cw[0]]) != COREWINDOW_OWNER:
            raise ValueError("CoreWindow in %s view must map to %s" % (view, COREWINDOW_OWNER))
    return classes, warnings


class RegistryBlock:
    __slots__ = ("lines", "key_raw", "key", "normkey", "timestamp")

    def __init__(self, key_raw=None, timestamp=None):
        self.lines = []
        self.key_raw = key_raw
        self.key = unescape_wine_key(key_raw) if key_raw is not None else None
        self.normkey = self.key.lower() if self.key is not None else None
        self.timestamp = timestamp

    def dllpath_lines(self):
        out = []
        for idx, line in enumerate(self.lines):
            m = DLLPATH_LINE_RE.match(line.rstrip("\r\n"))
            if m:
                out.append((idx, m.group(1)))
        return out

    def dllpath(self):
        vals = self.dllpath_lines()
        if not vals:
            return None
        return unescape_reg_string(vals[-1][1])

    def set_dllpath(self, path):
        escaped = escape_reg_string(path)
        vals = self.dllpath_lines()
        if len(vals) > 1:
            raise ValueError("multiple DllPath values under %s" % self.key)
        if vals:
            idx = vals[0][0]
            old = self.lines[idx]
            eol = "\r\n" if old.endswith("\r\n") else ("\n" if old.endswith("\n") else "")
            self.lines[idx] = '"DllPath"="%s"%s' % (escaped, eol)
        else:
            eol = "\r\n" if (self.lines and self.lines[0].endswith("\r\n")) else "\n"
            insert_at = len(self.lines)
            # Insert before trailing blank/comment lines belonging to the next block? Blocks split at headers;
            # comments before next key stay in this block. Keep them after our value for simplicity.
            self.lines.insert(insert_at, '"DllPath"="%s"%s' % (escaped, eol))


def parse_wine_registry(text):
    """Parse a Wine system.reg/user.reg text into (preamble_lines, blocks, eol).

    Lines are kept verbatim (including line endings) so untouched blocks are
    written back byte-for-byte.
    """
    eol = "\r\n" if "\r\n" in text else "\n"
    lines = text.splitlines(keepends=True)
    preamble = []
    blocks = []
    cur = None
    for line in lines:
        stripped = line.rstrip("\r\n")
        m = KEY_HEADER_RE.match(stripped)
        if m and stripped.startswith("["):
            cur = RegistryBlock(m.group(1), m.group(2))
            cur.lines.append(line)
            blocks.append(cur)
        elif cur is None:
            preamble.append(line)
        else:
            cur.lines.append(line)
    return preamble, blocks, eol


def dllpath_from_block(block):
    if block.key is None:
        return None
    return block.dllpath()


def validate_generated_against_system_reg(generated, blocks):
    """Check the prefix registry against generated class data.

    Returns dict with ok, problems, stats. Does not modify anything.
    """
    problems = []
    by_norm = {}
    duplicates = []
    for b in blocks:
        if b.key is None:
            continue
        if b.normkey in by_norm:
            duplicates.append(b.key)
        by_norm.setdefault(b.normkey, []).append(b)

    for key in sorted(duplicates):
        # Only duplicate keys within our managed class namespace are fatal.
        if "\\activatableclassid\\" in ("\\" + key):
            problems.append("duplicate registry block: %s" % key)
    missing = []
    wrong = []
    present = 0
    expected_keys = 0
    corewindow_blocks = []
    for view_key, prefix in VIEW_PREFIXES.items():
        for cls, dll in generated[view_key].items():
            expected_keys += 1
            norm = (prefix + "\\" + cls).lower()
            entries = by_norm.get(norm, [])
            if not entries:
                missing.append("%s view: %s" % (view_key, cls))
                continue
            present += 1
            for b in entries:
                val = dllpath_from_block(b)
                if val is None or normalize_win_path(val) != normalize_win_path(dll):
                    wrong.append("%s view: %s -> %r (expected %s)" %
                                 (view_key, cls, val, dll))
    # CoreWindow-specific checks over the whole file (both views, all blocks).
    for b in blocks:
        if b.key is None:
            continue
        if b.key.lower().endswith("\\activatableclassid\\" + COREWINDOW.lower()):
            corewindow_blocks.append(b)
    for b in corewindow_blocks:
        val = dllpath_from_block(b)
        if val is None or dll_basename(val) != COREWINDOW_OWNER:
            problems.append("CoreWindow block maps to %r (must be %s only): %s" %
                            (val, COREWINDOW_OWNER, b.key))
        if val and dll_basename(val) == COREWINDOW_FORBIDDEN_OWNER:
            problems.append("CoreWindow still maps to %s: %s" % (COREWINDOW_FORBIDDEN_OWNER, b.key))
    total_cw = sum(1 for b in blocks if b.key and
                   b.key.lower().endswith("\\activatableclassid\\" + COREWINDOW.lower()))
    if total_cw != 2:
        problems.append("expected exactly 2 CoreWindow keys (one per HKLM view), found %d" % total_cw)
    if missing:
        problems.append("missing %d generated class keys (first: %s)" % (len(missing), missing[0]))
    if wrong:
        problems.append("wrong DllPath for %d generated class keys (first: %s)" % (len(wrong), wrong[0]))
    return {
        "ok": not problems,
        "problems": problems,
        "missing": missing,
        "wrong": wrong,
        "present": present,
        "expected": expected_keys,
        "corewindow_blocks": len(corewindow_blocks),
        "corewindow_ok": len(corewindow_blocks) == 2 and all(
            (dllpath_from_block(b) or "").lower().endswith("\\" + COREWINDOW_OWNER)
            for b in corewindow_blocks),
    }


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()
