"""Focused checks for offline rigid stream expansion."""
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from unindex_rigid import unindex_entry, unindex_sidecar


def pad(data):
    return data + bytes(-len(data) % 16)


def fixture(col=False, strip=True):
    # Eight easily recognized vertices; near is four triangles, far is one.
    nv, nv0, ni, nil = 8, 8, 12, 3
    flags = 1 | (0x40 if strip else 0)  # normals distinguish source stride
    head = struct.pack("<IIIBBBB3h3hI", nv, ni, nil, int(col), 0, 0, flags,
                       0, 0, 0, 1, 1, 1, nv0)
    vb, plain = bytearray(), bytearray()
    for i in range(nv):
        attrs = struct.pack("<HHbbbbhhh", i, i + 10, 1, 2, 3, 0, i, i + 1, i + 2)
        vb += attrs + (struct.pack("<I", 0xABC00000 + i) + b"\0\0" if col else b"")
        plain += attrs
    out = pad(head) + pad(vb) + pad(struct.pack("<%dH" % nv, *range(nv)))
    out += pad(struct.pack("<12H", 0, 1, 2, 2, 1, 3, 4, 5, 6, 6, 5, 7))
    out += pad(struct.pack("<3H", 0, 2, 3))
    if col:
        out += pad(plain) + pad(struct.pack("<4H", 10, 11, 12, 13))
    out += pad(struct.pack("<%dH" % nv, *range(nv)))
    if strip:
        # Equivalent triangle list with a degenerate connector between strips.
        near_st = (0, 1, 2, 3, 3, 4, 4, 5, 6, 7)
        far_st = (0, 2, 3)
        out += pad(struct.pack("<IIII", len(near_st), len(far_st), 0, 0))
        out += pad(struct.pack("<%dH" % len(near_st), *near_st))
        out += pad(struct.pack("<%dH" % len(far_st), *far_st))
    return bytes(out), bytes(vb), bytes(plain)


class UnindexRigidTests(unittest.TestCase):
    def test_expands_shortest_strip_and_keeps_degenerate_connectors(self):
        entry, vb, _ = fixture(strip=True)
        # Force no appended feature assumption: determine the original end via parsing the fixture bytes.
        original = len(entry)
        out = unindex_entry(entry)
        self.assertEqual(out[15] & 4, 4)
        # Header starts directly after original entry; primary streams follow it.
        n, f, np, fp = struct.unpack_from("<4I", out, original)
        self.assertEqual((n, f, np, fp), (10, 3, 4 | 14 << 8, 3 | 14 << 8))   # prim | stride << 8 (normals kept: 14 bytes)
        near = out[original + 16:original + 16 + 10 * 14]
        seq = [struct.unpack_from("<H", near, i * 14)[0] for i in range(n)]
        self.assertEqual(seq, [0, 1, 2, 3, 3, 4, 4, 5, 6, 7])
        actual = []
        for i in range(len(seq) - 2):
            tri = (seq[i], seq[i + 1], seq[i + 2]) if i % 2 == 0 else (seq[i + 1], seq[i], seq[i + 2])
            if len(set(tri)) == 3:
                actual.append(tri)
        self.assertEqual(actual, [(0, 1, 2), (2, 1, 3), (4, 5, 6), (6, 5, 7)])

    def test_triangle_list_fallback_lod_and_colored_plain_streams(self):
        entry, _vb, plain = fixture(col=True, strip=False)
        out = unindex_entry(entry)
        start = len(entry)
        n, f, np, fp = struct.unpack_from("<4I", out, start)
        self.assertEqual((n, f, np, fp), (12, 3, 3 | 14 << 8, 3 | 14 << 8))
        source_stride = 14
        stream_stride = 14
        prim_start = start + 16
        prim_end = prim_start + ((n * stream_stride + 15) & ~15) + ((f * stream_stride + 15) & ~15)
        near_plain_expected = b"".join(plain[i * source_stride:(i + 1) * source_stride]
                                        for i in (0, 1, 2, 2, 1, 3, 4, 5, 6, 6, 5, 7))
        self.assertEqual(out[prim_start:prim_start + n * stream_stride], near_plain_expected)
        # Far LOD is independently expanded from its own triangle list.
        far_start = prim_start + ((n * stream_stride + 15) & ~15)
        self.assertEqual(out[far_start:far_start + f * stream_stride],
                         b"".join(plain[i * source_stride:(i + 1) * source_stride] for i in (0, 2, 3)))

    def test_sidecar_keeps_unselected_mixed_record_and_keys(self):
        entry, _, _ = fixture()
        keys = [(0x10203040, 0x55667788), (0xDEADBEEF, 0x12345678)]
        other = b"texture record / opaque payload"
        header_end = 16 + 16 * 2
        source = (b"GESC" + struct.pack("<III", 3, 2, 0)
                  + struct.pack("<IIII", *keys[0], header_end, len(entry))
                  + struct.pack("<IIII", *keys[1], header_end + len(entry), len(other))
                  + entry + other)
        out, changed = unindex_sidecar(source, {keys[0]})
        self.assertEqual(changed, 1)
        self.assertEqual(struct.unpack_from("<II", out, 8), (2, 0))
        a = struct.unpack_from("<IIII", out, 16)
        b = struct.unpack_from("<IIII", out, 32)
        self.assertEqual(a[:2], keys[0]); self.assertEqual(b[:2], keys[1])
        self.assertEqual(out[b[2]:b[2] + b[3]], other)

    def test_rejects_baked_skin_and_truncated_geometry(self):
        entry, _, _ = fixture()
        for flag in (0x10, 0x80, 0x04):
            bad = bytearray(entry); bad[15] |= flag
            with self.assertRaises(ValueError):
                unindex_entry(bytes(bad))
        with self.assertRaises(ValueError):
            unindex_entry(entry[:-1])


def _plain_vertex(plain, i):
    # Fixture plain vertex has UV, normal, position; output omits the normal.
    off = i * 14
    return plain[off:off + 4] + plain[off + 8:off + 14]


if __name__ == "__main__":
    unittest.main()
