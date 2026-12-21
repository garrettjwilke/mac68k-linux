#!/usr/bin/env python3
"""Combine a 68000 and 68020 bFLT binary into one NFAT universal binary.

Usage: mkfat.py OUT [BIN_68000] [BIN_68020]
  Pass "" or "-" for a missing architecture slice.
  If only one slice exists or both slices are identical, copies it as-is.
  Otherwise writes a 32-byte NFAT header with 4096-byte page-aligned slices
  so binfmt_flat can still vm_mmap text separately from data on nommu.
"""
import os
import struct
import sys

PAGE = 4096
TRAILER = b'NUGAPP1\n'


def load(path):
    if not path or path == '-' or not os.path.isfile(path):
        return None
    with open(path, 'rb') as f:
        return f.read()


def main():
    if len(sys.argv) < 3 or len(sys.argv) > 4:
        sys.exit('usage: mkfat.py OUT BIN_68000 [BIN_68020]')
    out_path = sys.argv[1]
    b68k = load(sys.argv[2])
    b020 = load(sys.argv[3]) if len(sys.argv) == 4 else None

    if b68k is None and b020 is None:
        sys.exit('mkfat.py: neither input binary exists')
    if b020 is None or b68k == b020:
        with open(out_path, 'wb') as f:
            f.write(b68k)
        os.chmod(out_path, 0o755)
        return
    if b68k is None:
        with open(out_path, 'wb') as f:
            f.write(b020)
        os.chmod(out_path, 0o755)
        return

    if not b68k.startswith(b'bFLT') or not b020.startswith(b'bFLT'):
        # Not bFLT (e.g. text stub or script): copy 68000 version as-is
        with open(out_path, 'wb') as f:
            f.write(b68k)
        os.chmod(out_path, 0o755)
        return

    is_app = b68k.endswith(TRAILER) or b020.endswith(TRAILER)
    off_68000 = PAGE
    off_68020 = (off_68000 + len(b68k) + PAGE - 1) & ~(PAGE - 1)

    hdr = struct.pack('>4sIIIIIII', b'NFAT', 1,
                      off_68000, len(b68k), off_68020, len(b020), 0, 0)
    out = bytearray(hdr)
    out += bytes(off_68000 - len(out))
    out += b68k
    out += bytes(off_68020 - len(out))
    out += b020
    if is_app and not out.endswith(TRAILER):
        out += TRAILER

    with open(out_path, 'wb') as f:
        f.write(out)
    os.chmod(out_path, 0o755)


if __name__ == '__main__':
    main()
