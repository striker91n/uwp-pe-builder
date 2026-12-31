#!/usr/bin/env python3
"""Set PE TimeDateStamp fields (PE header + debug directory entries) to a fixed
value so the mod DLL build is reproducible and byte-identical to the
device-tested binary. Usage: normalize-pe-timestamp.py FILE TIMESTAMP"""
import struct
import sys


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: normalize-pe-timestamp.py FILE TIMESTAMP")
    path = sys.argv[1]
    ts = int(sys.argv[2], 0) & 0xFFFFFFFF
    d = bytearray(open(path, "rb").read())
    if d[:2] != b"MZ":
        raise SystemExit("not MZ")
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    if d[pe:pe + 4] != b"PE\0\0":
        raise SystemExit("not PE")
    struct.pack_into("<I", d, pe + 8, ts)
    nsec = struct.unpack_from("<H", d, pe + 6)[0]
    opt_size = struct.unpack_from("<H", d, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from("<H", d, opt)[0]
    if magic == 0x10B:
        dd_off = opt + 96
    elif magic == 0x20B:
        dd_off = opt + 112
    else:
        raise SystemExit("unknown optional header magic")
    # section table for RVA -> file offset
    sec_off = opt + opt_size
    secs = []
    for i in range(nsec):
        o = sec_off + i * 40
        vaddr = struct.unpack_from("<I", d, o + 12)[0]
        rawsize = struct.unpack_from("<I", d, o + 16)[0]
        rawptr = struct.unpack_from("<I", d, o + 20)[0]
        secs.append((vaddr, rawsize, rawptr))

    def rva(x):
        for vaddr, rawsize, rawptr in secs:
            if vaddr <= x < vaddr + rawsize:
                off = rawptr + (x - vaddr)
                if 0 <= off < len(d):
                    return off
        return None

    # IMAGE_DIRECTORY_ENTRY_DEBUG = 6
    dbg_rva, dbg_size = struct.unpack_from("<II", d, dd_off + 6 * 8)
    if dbg_rva and dbg_size:
        off = rva(dbg_rva)
        if off is not None:
            for i in range(dbg_size // 28):
                entry = off + i * 28
                if entry + 28 <= len(d):
                    struct.pack_into("<I", d, entry + 4, ts)
    open(path, "wb").write(d)


if __name__ == "__main__":
    main()
