"""Offline checks for the VERIWAVE container. No device I/O."""
import lzma
from pathlib import Path
import runpy
import struct
import unittest
from unittest.mock import patch

root = Path(__file__).resolve().parents[1]
pack = runpy.run_path(str(root / "scripts/make-flash-image.py"))
trampoline = struct.pack(">4I", 0x3C1A8001, 0x275A1000, 0x03400008, 0)


class ImageTests(unittest.TestCase):
    def test_roundtrip(self):
        image = trampoline + bytes(range(255))
        blob, entry = pack["build"](image, "linux.img", "test")
        magic, load, size, jump, seed = struct.unpack_from(">4IH", blob)
        self.assertEqual((magic, load, size, jump, entry),
                         (0xA0000003, 0x80010000, len(blob)-64, load, 0x80011000))
        self.assertEqual(struct.unpack_from(">I", blob, 60)[0], 0xBFC10000)
        self.assertEqual(pack["checksum16"](blob[64:], seed), 0)
        # The monitor stops at the declared length. Restore the unknown-size
        # marker for liblzma, which also consumes the stream end marker.
        self.assertEqual(int.from_bytes(blob[69:77], "little"), len(image))
        stream = blob[64:69] + b"\xff" * 8 + blob[77:]
        self.assertEqual(lzma.decompress(stream, format=lzma.FORMAT_ALONE), image)
        self.assertNotEqual(pack["checksum16"](blob[64:-1] + bytes([blob[-1] ^ 1]), seed), 0)

    def test_wrong_trampoline(self):
        with self.assertRaises(ValueError):
            pack["build"](bytes(64), "linux.img", "test")

    def test_partition_limit(self):
        with patch.dict(pack["build"].__globals__, PARTITION=64):
            with self.assertRaisesRegex(ValueError, "exceeds"):
                pack["build"](trampoline, "linux.img", "test")


if __name__ == "__main__":
    unittest.main()
