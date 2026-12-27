#!/usr/bin/env python3
"""leave_slots.py FIRMWARE.uf2 OUT.uf2: the way back from the two update slots to a firmware without them.

A card with the two-slot layout (partitions.json) puts any firmware it gets by USB into a slot, where only one
built with A2PICOMB_OTA works properly. OUT.uf2 is the same firmware marked for a fixed address ("absolute"),
so it goes over the layout, to the start of the flash, as on a card that never had slots.
"""
import struct
import sys

RP2350_ARM_S, ABSOLUTE = 0xE48BFF59, 0xE48BFF57
BLOCK = struct.Struct("<8I")
MAGIC = 0x0A324655, 0x9E5D5157, 0x0AB16F30


def main(source, target):
    with open(source, "rb") as f:
        data = f.read()
    keep = []
    for at in range(0, len(data), 512):
        block = data[at:at + 512]
        if len(block) != 512 or (*struct.unpack_from("<2I", block), struct.unpack_from("<I", block, 508)[0]) != MAGIC:
            sys.exit("%s isn't a .uf2 file" % source)
        if BLOCK.unpack_from(block)[7] == RP2350_ARM_S:
            keep.append(block)
    if not keep or min(BLOCK.unpack_from(b)[3] for b in keep) != 0x10000000:
        sys.exit("no firmware for this card in %s" % source)
    if [BLOCK.unpack_from(b)[5:7] for b in keep] != [(n, len(keep)) for n in range(len(keep))]:
        sys.exit("%s isn't complete: get it again" % source)
    start = b"".join(b[32:288] for b in keep[:16])       # its block for the boot ROM: 0x8000 is "on trial"
    at = start.find(b"\xd3\xde\xff\xff\x42\x01")
    if at < 0 or start[at + 7] & 0x80:
        sys.exit("%s is for the slots (A2PICOMB_OTA): give a firmware without them" % source)
    with open(target, "wb") as f:
        for n, block in enumerate(keep):
            m0, m1, flags, addr, size, _, _, _ = BLOCK.unpack_from(block)
            f.write(BLOCK.pack(m0, m1, flags, addr, size, n, len(keep), ABSOLUTE) + block[32:])
    print("%s: goes over the two-slot layout, by USB" % target)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(*sys.argv[1:])
