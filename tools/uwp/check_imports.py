#!/usr/bin/env python3
"""Check whether a PE32 image imports a named function from a DLL.

Usage: check_imports.py PE_FILE DLL_NAME SYMBOL [present|absent]
Exit 0 when the requested condition holds, 1 otherwise (or parse error).
Pure standard library; used by the build recipe's compiled-marker gates."""
import struct
import sys


def u16(d, o):
    return struct.unpack_from("<H", d, o)[0]


def u32(d, o):
    return struct.unpack_from("<I", d, o)[0]


def imports(path):
    d = open(path, "rb").read()
    if d[:2] != b"MZ":
        raise ValueError("not MZ")
    pe = u32(d, 0x3C)
    if d[pe:pe + 4] != b"PE\0\0":
        raise ValueError("not PE")
    nsec = u16(d, pe + 6)
    opt_size = u16(d, pe + 20)
    opt = pe + 24
    if u16(d, opt) != 0x10B:
        raise ValueError("not PE32")
    dd_off = opt + 96
    sec_off = opt + opt_size
    secs = []
    for i in range(nsec):
        o = sec_off + i * 40
        vsize = u32(d, o + 8)
        vaddr = u32(d, o + 12)
        rawsize = u32(d, o + 16)
        rawptr = u32(d, o + 20)
        secs.append((vaddr, max(vsize, rawsize), rawptr, rawsize))

    def rva(x):
        for vaddr, span, rawptr, rawsize in secs:
            if vaddr <= x < vaddr + span and rawsize:
                off = rawptr + (x - vaddr)
                if 0 <= off < len(d):
                    return off
        return None

    def cstr(x):
        off = rva(x)
        if off is None:
            return None
        end = d.find(b"\0", off)
        if end < 0:
            return None
        return d[off:end].decode("latin1", "replace")

    out = []
    rva_imp = u32(d, dd_off + 8)
    if not rva_imp:
        return out
    off = rva(rva_imp)
    if off is None:
        return out
    while off + 20 <= len(d):
        orig, ts, fwd, name_rva, first = struct.unpack_from("<IIIII", d, off)
        if orig == 0 and ts == 0 and fwd == 0 and name_rva == 0 and first == 0:
            break
        dll = (cstr(name_rva) or "").lower()
        thunk_rva = orig or first
        toff = rva(thunk_rva)
        if toff is not None:
            while toff + 4 <= len(d):
                val = u32(d, toff)
                if val == 0:
                    break
                if not (val & 0x80000000):
                    hint_off = rva(val)
                    if hint_off is not None:
                        end = d.find(b"\0", hint_off + 2)
                        if end > 0:
                            out.append((dll, d[hint_off + 2:end].decode("latin1", "replace")))
                toff += 4
        off += 20
    return out


def main():
    if len(sys.argv) != 5:
        raise SystemExit("usage: check_imports.py PE DLL SYMBOL present|absent")
    path, dll, sym, want = sys.argv[1:5]
    want = want.lower()
    dll = dll.lower()
    found = any(d == dll and s == sym for d, s in imports(path))
    ok = found if want == "present" else (not found)
    if not ok:
        print(f"{path}: import {dll}!{sym} {'missing' if want == 'present' else 'still present'}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as exc:
        print(f"check_imports: {exc}", file=sys.stderr)
        sys.exit(2)
