#!/usr/bin/env python3
"""Build the 800K Mac floppies that boot straight into our loader.

Each disk is a valid (nearly empty) HFS volume, because the Plus ROM mounts
the volume before it runs the boot blocks. Disk 1 holds one file, "Linux",
whose data fork is  [stage 2, padded to 16 KB][compressed image, part 1].
Our boot blocks get the byte offset of that data patched in and read it
with the ROM's .Sony driver.

A compressed image ("stream": the kernel's gzip stream, its ROMfs's, and
their total size) that doesn't fit continues on a disk 2 (not bootable),
in a file "Linux 2":  [512-byte header][compressed image, part 2].
Several streams can share one disk 1 when they differ only after the part
on disk 1 (the same kernel, different ROMfs): each gets its own disk 2,
and which one is inserted at boot picks the system. Stage 2 gets the disk 2
offset, the longest part 2 and a build id patched into its header; each
disk 2 header has the build id, its length and a name for messages.

  mkfloppy.py --header SYSTEM6.image --boot boot.bin --stage2 stage2.bin
              --stream NAME,KIND,FILE [--stream ...] --out disk.dsk
              [--split BYTES]
  writes disk.dsk + disk.image (DiskCopy 4.2), and disk-2.dsk (one stream)
  or disk-2-NAME.dsk (several) + .image when a disk 2 is needed. --split
  caps part 1, to test two disks.

  --size BYTES: a disk of that size, not 800K -- a hard disk image (raw
  .dsk only: DiskCopy 4.2 is for floppies) for Floppy Emu's HD20 mode,
  which the Plus ROM boots from through the same .Sony driver: everything
  on the one disk, no disk 2. The image goes on it unpacked (stage 2's
  S2_RAW): reading twice as much is far quicker than a minute of unzipping.
  --apps DIR puts DIR's Applications and Games folders on it too (Linux
  reads the HD20 as /dev/hd0), --volname names the volume.
"""
import argparse
import os
import struct
import time
import zlib

import machfs

DISK = 819200
BB_CODE = 0x8A               # boot code offset (bbEntry is bra.w to here)
STAGE2_SIZE = 0x4000
MAGIC = b'MacPlusLinuxBoot'  # first 16 bytes of the disk 1 payload
D2_MAGIC = b'MacPlusLinuxDsk2'
D2_HDR_SIZE = 512
S2_PART2_OFF, S2_PART2_LEN, S2_BUILD_ID, S2_FLAGS = 28, 32, 36, 40   # layout.h
S2_RAW = 1
S2_ALT = 2                     # layout.h: a hard disk's second system (DOOM)
S2_ROOT_OFF = 44               # layout.h: the root left on the disk (the hard disk's)
S2_K020_OFF, S2_K020_LEN, S2_ROOT020_OFF = 48, 52, 56   # layout.h: unified HD 68020 kernel + rootfs
ALT_MAGIC = b'MacPlusLinuxDOOM'
ALT_HDR_SIZE = 512
RAW_MAX = 0x3A0000 - 0x40000   # layout.h: HEAP_ADDR - COMP_FLOOR


def dc42(data, name):
    """Wrap an 800K raw image in a DiskCopy 4.2 header."""
    ck = 0
    for i in range(0, len(data), 2):
        ck = (ck + ((data[i] << 8) | data[i + 1])) & 0xffffffff
        ck = ((ck >> 1) | (ck << 31)) & 0xffffffff
    hdr = bytes([len(name)]) + name.ljust(63, b'\0')
    hdr += struct.pack('>IIIIBBH', len(data), 0, ck, 0, 1, 0x22, 0x0100)
    return hdr + data


APPS = None        # --apps: a folder of Applications and Games for the volume
VOLNAME = None     # --volname: the volume's name, if not the file's
ROMS = None        # --roms: a folder of Game Boy cartridges (.gb) for the volume's ROMs
WALLS = None       # --wallpapers: a folder of MacPaint pictures for the volume's Wallpapers


def add_apps(vol, src):
    """The apps and games (src/Applications, src/Games) as the apps floppy
    has them (mkappsdisk.py): type APPL, creator NUGL. Returns their bytes."""
    total = 0
    for folder in ('Applications', 'Games'):
        d = os.path.join(src, folder)
        if not os.path.isdir(d):
            continue
        f = machfs.Folder()
        for name in sorted(os.listdir(d)):
            app = machfs.File()
            app.type, app.creator = b'APPL', b'NUGL'
            app.data = open(os.path.join(d, name), 'rb').read()
            f[name] = app
            total += len(app.data)
        vol[folder] = f
    return total


def add_roms(vol, src):
    """src's Game Boy cartridges (.gb, .gbc) in a folder ROMs in Games, for
    GB Emu (the user's own: never in the repository -- gbemu/, ignored)"""
    f, total = machfs.Folder(), 0
    for name in sorted(os.listdir(src)):
        if not name.lower().endswith(('.gb', '.gbc')):
            continue
        r = machfs.File()
        r.type, r.creator = b'BINA', b'????'
        r.data = open(os.path.join(src, name), 'rb').read()
        f[name[:31]] = r
        total += len(r.data)
    if total:
        if 'Games' not in vol:
            vol['Games'] = machfs.Folder()
        vol['Games']['ROMs'] = f
    return total


def add_walls(vol, src):
    """src's pictures (MacPaint documents: mkwallpapers.py's) in a folder
    Wallpapers, for the desktop's Wallpaper window"""
    f, total = machfs.Folder(), 0
    for name in sorted(os.listdir(src)):
        if name.startswith('.'):
            continue
        p = machfs.File()
        p.type, p.creator = b'PNTG', b'MPNT'
        p.data = open(os.path.join(src, name), 'rb').read()
        f[name[:31]] = p
        total += len(p.data)
    if total:
        vol['Wallpapers'] = f
    return total


ALT = None                     # (--alt: (file name, its data), in Games:Doom Files too)


def hfs(name, data):
    vol = machfs.Volume()
    vol.name = VOLNAME or name
    vol.crdate = vol.mddate = int(time.time()) + 2082844800
    f = machfs.File()
    f.type, f.creator = b'BINA', b'????'
    f.data = data
    vol[name] = f
    if APPS:
        add_apps(vol, APPS)
    if ALT:
        # (the second system, DOOM: in Games, a folder of its own -- stage 2
        # finds it by where it is on the disk, written in at the end, not
        # by its name)
        g = machfs.File()
        g.type, g.creator = b'BINA', b'????'
        g.data = ALT[1]
        if 'Games' not in vol:
            vol['Games'] = machfs.Folder()
        d = machfs.Folder()
        d[ALT[0]] = g
        vol['Games']['Doom Files'] = d
    if ROMS:
        add_roms(vol, ROMS)
    if WALLS:
        add_walls(vol, WALLS)
    return bytearray(vol.write(size=DISK, align=512, desktopdb=False, bootable=False))


def volume(name, data):
    """An HFS volume holding the file (and --apps); returns (disk, data offset)."""
    disk = hfs(name, data)
    off = disk.find(data[:16])
    assert off > 0 and off % 512 == 0, 'data not found or not block aligned'
    assert disk[off:off + len(data)] == data, 'data is not contiguous on disk'
    return disk, off


def fits(name, n):
    try:
        hfs(name, bytes(n))
        return True
    except machfs.main.OutOfSpaceError:
        return False


def capacity(name):
    """Largest single-file size an 800K volume called name can hold."""
    lo, hi = 0, DISK
    while hi - lo > 1:
        mid = (lo + hi) // 2
        lo, hi = (mid, hi) if fits(name, mid) else (lo, mid)
    return lo


def write(path, disk, name):
    open(path, 'wb').write(disk)
    if len(disk) == 819200:		# (DiskCopy 4.2: floppies only)
        open(path[:-4] + '.image', 'wb').write(dc42(bytes(disk), name))


def unpack(comp):
    """The gzip streams of a compressed image, unpacked one after another."""
    out = bytearray()
    rest = comp[:-4]
    while rest:
        d = zlib.decompressobj(31)
        out += d.decompress(rest)
        assert d.eof, 'a gzip stream cut short'
        rest = d.unused_data
    size = struct.unpack('>I', comp[-4:])[0]
    assert len(out) == size, 'unpacked %d bytes, the image says %d' % (len(out), size)
    return bytes(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--header', required=True,
                    help='Mac boot floppy (raw or DiskCopy 4.2) to copy the boot block header from')
    ap.add_argument('--boot', required=True, help='boot block code, assembled at offset 0x8A')
    ap.add_argument('--stage2', required=True, help='stage 2, starts with %r' % MAGIC)
    ap.add_argument('--stream', required=True, action='append',
                    help='NAME,KIND,FILE: a compressed image (KIND names its disk 2)')
    ap.add_argument('--out', required=True, help='disk 1 .dsk path')
    ap.add_argument('--split', type=int, help='at most this many compressed bytes on disk 1')
    ap.add_argument('--size', type=int, help='disk size in bytes (a hard disk image); 800K if not given')
    ap.add_argument('--apps', help='a folder with Applications and Games to put on the disk too')
    ap.add_argument('--roms', help='a folder of Game Boy cartridges (.gb) to put in a ROMs folder on it')
    ap.add_argument('--wallpapers', help='a folder of MacPaint pictures to put in a Wallpapers folder on it')
    ap.add_argument('--volname', help="the volume's name (else Linux)")
    ap.add_argument('--root', help='--size: the root\'s ROMfs, unpacked, after the stream (a kernel '
                    'alone): left on the disk, the kernel reads it (S2_ROOT_OFF)')
    ap.add_argument('--kernel020', help='--size: unified HD 68020/Radius kernel (stream or raw binary), '
                    'auto-selected by stage2 when MC68020 is detected')
    ap.add_argument('--root020', help='--size: unified HD 68020 ROMfs, unpacked, used with --kernel020')
    ap.add_argument('--packed', action='store_true',
                    help='--size: keep the image compressed (it must fit a 2 MB Mac\'s RAM to be read)')
    ap.add_argument('--alt', help='NAME,FILE: a hard disk\'s second system (a kernel + ROMfs image, '
                    'mkimage.sh\'s): after a flag block, booted once when that\'s armed')
    a = ap.parse_args()
    global APPS, VOLNAME, ROMS, WALLS
    APPS, VOLNAME, ROMS, WALLS = a.apps, a.volname, a.roms, a.wallpapers
    assert a.out.endswith('.dsk')
    global DISK
    if a.size:
        assert a.size % 512 == 0 and a.size >= 819200, '--size: a multiple of 512, at least 800K'
        DISK = a.size

    src = open(a.header, 'rb').read()
    off = 84 if len(src) >= 819200 + 84 else 0   # DiskCopy 4.2 (with or without tags)
    hdr = bytearray(src[off:off + BB_CODE])
    assert hdr[:2] == b'LK', 'no LK boot block signature in header source'
    # The Plus ROM only calls the boot block code (jsr 2(a6)) when the high
    # byte of bbVersion is 0x44 ('D'); otherwise it runs its built-in boot.
    hdr[6] = 0x44

    stage2 = bytearray(open(a.stage2, 'rb').read())
    assert stage2.startswith(MAGIC), 'stage 2 does not start with the magic'
    assert len(stage2) <= STAGE2_SIZE, 'stage 2 too big'
    stage2 = stage2.ljust(STAGE2_SIZE, b'\0')
    streams = []
    for spec in a.stream:
        name, kind, path = spec.split(',', 2)
        streams.append((name, kind, open(path, 'rb').read()))

    if a.size and not a.packed:
        # A hard disk: room enough to keep the image unpacked.
        assert len(streams) == 1, '--size: one stream'
        name, kind, comp = streams[0]
        raw = unpack(comp)
        assert len(raw) <= RAW_MAX, '%s unpacked is %d bytes, more than %d' % (name, len(raw), RAW_MAX)
        streams = [(name, kind, raw)]
        struct.pack_into('>I', stage2, S2_FLAGS, S2_RAW)
        if a.alt:
            global ALT
            alt_name, alt_path = a.alt.split(',', 1)
            alt_raw = open(alt_path, 'rb').read()
            assert len(alt_raw) <= RAW_MAX, '%s unpacked is %d bytes, more than %d' % (alt_name, len(alt_raw), RAW_MAX)
            ALT = (alt_name, ALT_MAGIC + struct.pack('>I', 0) + bytes(ALT_HDR_SIZE - 20) + alt_raw)

    n1 = capacity('Linux') - STAGE2_SIZE
    if a.split:
        n1 = min(n1, a.split)
    if len(streams) == 1:
        n1 = min(n1, len(streams[0][2]))
    part1 = streams[0][2][:n1]
    for name, _, comp in streams:
        assert len(comp) > n1 or len(streams) == 1, '%s fits on disk 1 alone' % name
        assert comp[:n1] == part1, '%s differs from %s on disk 1' % (name, streams[0][0])
    build_id = zlib.crc32(bytes(stage2) + part1)

    base = a.out[:-4]
    for stale in [f for f in os.listdir(os.path.dirname(a.out) or '.')
                  if f.startswith(os.path.basename(base) + '-2')]:
        os.remove(os.path.join(os.path.dirname(a.out) or '.', stale))
    longest = 0
    d2_off = None
    made = []
    for name, kind, comp in streams:
        part2 = comp[n1:]
        if not part2:
            continue
        out2 = base + ('-2.dsk' if len(streams) == 1 else '-2-%s.dsk' % name)
        d2_hdr = D2_MAGIC + struct.pack('>II', build_id, len(part2)) + kind.encode().ljust(16, b'\0')[:16]
        d2_data = d2_hdr.ljust(D2_HDR_SIZE, b'\0') + part2
        try:
            disk2, off2 = volume('Linux 2', d2_data)
        except machfs.main.OutOfSpaceError:
            raise SystemExit('%s too big for two disks: %d bytes left for disk 2'
                             % (name, len(part2)))
        if a.size:
            raise SystemExit('%s too big for a %d-byte disk' % (name, DISK))
        assert d2_off in (None, off2), 'disk 2 data at different offsets'
        d2_off = off2
        longest = max(longest, len(part2))
        # Disk 2 has no boot blocks, so the ROM ejects it if booted from.
        write(out2, disk2, b'Linux 2')
        made.append((out2, len(part2), off2, len(d2_data)))
    if made:
        struct.pack_into('>III', stage2, S2_PART2_OFF, d2_off, longest, build_id)

    def pad_to_slot(buf, target_payload_off, align=0x10000):
        cur = STAGE2_SIZE + len(buf)
        want = target_payload_off if cur <= target_payload_off else ((cur + align - 1) & ~(align - 1))
        if want > cur:
            buf = buf + bytes(want - cur)
        return buf, STAGE2_SIZE + len(buf)

    if a.root:		# (on the disk right after the kernel -- unpacked, or its stream,
        # which must end with its size, so no padding when packed: the kernel reads
        # the root at any byte; unpacked HD aligns to fixed slots so differential OS
        # updates don't shift subsequent sections)
        assert a.size and len(streams) == 1, '--root: --size, one stream'
        if not a.packed:
            part1, root_off = pad_to_slot(part1, 0x1C0000)
        else:
            root_off = STAGE2_SIZE + len(part1)
        struct.pack_into('>I', stage2, S2_ROOT_OFF, root_off)
        part1 = part1 + open(a.root, 'rb').read()
    if a.kernel020:
        assert a.size and not a.packed and len(streams) == 1, '--kernel020: --size, unpacked, one stream'
        k020_bytes = open(a.kernel020, 'rb').read()
        if k020_bytes[:2] == b'\x1f\x8b':
            k020_raw = unpack(k020_bytes)
        else:
            k020_raw = k020_bytes
        assert len(k020_raw) <= RAW_MAX, 'kernel020 is %d bytes, more than %d' % (len(k020_raw), RAW_MAX)
        part1, k020_off = pad_to_slot(part1, 0x340000)
        part1 = part1 + k020_raw
        root020_off = 0
        if a.root020:
            part1, root020_off = pad_to_slot(part1, 0x500000)
            part1 = part1 + open(a.root020, 'rb').read()
        struct.pack_into('>III', stage2, S2_K020_OFF, k020_off, len(k020_raw), root020_off)
        print('unified 68020: kernel %d bytes at payload 0x%x, rootfs at payload 0x%x'
              % (len(k020_raw), k020_off, root020_off))
    data1 = bytes(stage2) + part1
    disk, data_off = volume('Linux', data1)
    if ALT:
        # (the second system: where its flag block is, and its length -- in
        # the header, which is on the disk already: written again there)
        alt_off = disk.find(ALT[1][:1024])		# (not the magic alone: stage 2 has it too)
        assert alt_off > 0 and alt_off % 512 == 0, 'the second system not found, or not block aligned'
        assert disk[alt_off:alt_off + len(ALT[1])] == ALT[1], 'the second system is not contiguous on disk'
        struct.pack_into('>II', stage2, S2_PART2_OFF, alt_off, len(ALT[1]) - ALT_HDR_SIZE)
        struct.pack_into('>I', stage2, S2_FLAGS, S2_RAW | S2_ALT)
        disk[data_off:data_off + STAGE2_SIZE] = stage2
        print('the second system, %s: %d bytes at disk offset 0x%x (its flag block)'
              % (ALT[0], len(ALT[1]) - ALT_HDR_SIZE, alt_off))

    code = bytearray(open(a.boot, 'rb').read())
    # boot code starts with: bra.s over two longs, the payload offset and length
    assert code[2:6] == b'PAYL', 'boot code has no PAYL slot at offset 2'
    struct.pack_into('>I', code, 2, data_off)
    struct.pack_into('>I', code, 6, len(data1))
    bb = hdr + code
    assert len(bb) <= 1024, 'boot code too big: %d bytes' % len(bb)
    disk[:len(bb)] = bb
    disk[len(bb):1024] = bytes(1024 - len(bb))
    write(a.out, disk, b'Linux')

    print('wrote %s: boot code %d bytes, payload %d bytes at disk offset 0x%x, %d bytes free'
          % (a.out, len(code), len(data1), data_off, DISK - data_off - len(data1)))
    for out2, n, off2, size in made:
        print('wrote %s: %d compressed bytes at disk offset 0x%x, %d bytes free'
              % (out2, n, off2 + D2_HDR_SIZE, DISK - off2 - size))


if __name__ == '__main__':
    main()
