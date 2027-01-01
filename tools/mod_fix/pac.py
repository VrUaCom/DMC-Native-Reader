"""PAC archives for the mod tools: the slots of one, and one out of slots."""
import struct


def u32(b, o):
    return struct.unpack_from('<I', b, o)[0]


def pac_slots(b):
    """Every slot's bytes; an empty slot (offset 0) is b''."""
    assert b[:4] == b'PAC\0'
    offs = [u32(b, 8 + 4 * i) for i in range(u32(b, 4))]
    ends = sorted(set(offs + [len(b)]))
    return [b[o:min(x for x in ends if x > o)] if 0 < o < len(b) else b'' for o in offs]


def build_pac(slots):
    """A PAC of these slots, each 16-aligned; an empty one keeps offset 0."""
    out = bytearray((8 + 4 * len(slots) + 15) & ~15)
    out[0:4] = b'PAC\0'
    struct.pack_into('<I', out, 4, len(slots))
    for i, s in enumerate(slots):
        if not s:
            continue
        out += b'\0' * (-len(out) % 16)
        struct.pack_into('<I', out, 8 + 4 * i, len(out))
        out += s
    return bytes(out)
