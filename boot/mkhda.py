#!/usr/bin/env python3
"""A SCSI disk image of the HD image: mkhda.py HD.dsk DRIVER.bin OUT.hda
For BlueSCSI (as HD00_512.hda) and Snow, or MAME (-hard). Block 0 the
Driver Descriptor Map, then an Apple partition map, the driver
(scsidrvr.S: the Plus ROM loads and runs it) and the HD image, unchanged,
as the HFS partition. The driver is told where that is."""
import struct
import sys

MAP_BLOCKS = 63			# the partition map's partition: blocks 1-63
DRV_START = 64
DRV_BLOCKS = 32
HFS_START = DRV_START + DRV_BLOCKS


def checksum(data):
    """Apple's driver checksum (pmBootCksum)"""
    s = 0
    for b in data:
        s = (s + b) & 0xFFFF
        s = ((s << 1) | (s >> 15)) & 0xFFFF
    return s or 0xFFFF


def entry(count, start, size, name, kind, status, boot=b''):
    e = struct.pack('>2sHIII32s32sIII', b'PM', 0, count, start, size,
                    name.encode(), kind.encode(), 0, size, status)
    if boot:		# pmLgBootStart, pmBootSize, pmBootAddr, ... pmBootCksum
        e += struct.pack('>IIIIIII', 0, len(boot), 0, 0, 0, 0, checksum(boot))
    return e.ljust(512, b'\0')


def main():
    hd, drv, out = sys.argv[1:4]
    vol = open(hd, 'rb').read()
    code = bytearray(open(drv, 'rb').read())
    assert len(vol) % 512 == 0 and len(code) <= DRV_BLOCKS * 512
    vol_blocks = len(vol) // 512
    i = code.index(b'NUGSCSI0') + 8
    code[i:i + 8] = struct.pack('>II', HFS_START, vol_blocks)
    code = bytes(code).ljust((len(code) + 511) & ~511, b'\0')
    total = HFS_START + vol_blocks

    ddm = struct.pack('>2sHIHHIH', b'ER', 512, total, 1, 1, 0, 1)
    ddm += struct.pack('>IHH', DRV_START, len(code) // 512, 1)
    disk = bytearray(ddm.ljust(512, b'\0'))
    disk += entry(3, 1, MAP_BLOCKS, 'Apple', 'Apple_partition_map', 0x37)
    disk += entry(3, DRV_START, DRV_BLOCKS, 'Macintosh', 'Apple_Driver', 0x7F, code)
    disk += entry(3, HFS_START, vol_blocks, 'Nugget HD', 'Apple_HFS', 0x37)
    disk = disk.ljust(DRV_START * 512, b'\0')
    disk += code.ljust(DRV_BLOCKS * 512, b'\0')
    disk += vol
    open(out, 'wb').write(disk)
    print('wrote %s: %d blocks, the driver %d bytes, the volume at block %d'
          % (out, total, len(code), HFS_START))


main()
