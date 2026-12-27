"""Pack a raw kernel.img into a VERIWAVE application image for Flash 0x10000.

The loader's autoboot (0x80f0405c) calls the same routine as `run`
(0x80f033a8) with the configured Application Address (0x9FC10000 = Flash
0x10000). Its first attempt, LZMA straight from that address, fails on a
header; it then accepts magic 0xA0000003 ("OSK image found"), decodes the
LZMA stream at header+0x40+[+0x38] to [+4] and jumps to [+0xC] after
disabling the NIC and syncing the caches.

Layout (64-byte header, big-endian, like the stock image):
  +0x00 0xA0000003 magic
  +0x04 load address (LZMA destination)
  +0x08 body size (bytes after the header)
  +0x0C entry (jump target after decoding)
  +0x10 16-bit checksum seed: checksum16(body, seed) == 0 as the loader's
        0x80f02394 computes it (checked by its tftp/xmodem path, not autoboot)
  +0x12 flags (0x05, as stock)
  +0x13 ASCII build text, +0x2C ASCII name, zero padded
  +0x38 page prefix length before LZMA (0: none)
  +0x3C Flash destination (0xBFC10000)
Body: LZMA-alone with the exact output size in the header (the loader
rejects the unknown-size form), standard lc=3 lp=0 pb=2.

Offline only:
    python scripts/make-flash-image.py release-fw7/binaries --out release-fw7/flash/fw-app.bin
"""
from pathlib import Path
import argparse
import hashlib
import json
import lzma
import struct

MAGIC = 0xA0000003
FLASH_DEST = 0xBFC10000
PARTITION = 0x1F0000		# Flash 0x010000..0x200000 ("firmware")
LOAD = 0x80010000		# kernel link address; kernel.img starts with a trampoline


def checksum16(data, initial):
    """Exact model of loader 0x80f02394 (replayed in release/tests)."""
    value = initial
    for i in range(0, len(data), 2):
        value += int.from_bytes(data[i:i+2].ljust(2, b'\0'), 'big')
        if value & 0x80000000:
            value = (value & 65535)+(value >> 16)
    while value >> 16:
        value = (value & 65535)+(value >> 16)
    return 0 if value == 65535 else value


def checksum_seed(body):
    folded = checksum16(body, 0)
    total = 65535 if folded == 0 else folded	# ones-complement sum of body
    seed = (65535 - total) & 65535
    if checksum16(body, seed) != 0:
        raise ValueError('checksum seed does not verify')
    return seed


def known_size_lzma(data):
    """Same stream as build.py of RAMRX2 (accepted by the loader on hardware):
    liblzma's unknown-size .lzma with the real size patched into the header.
    The loader stops at that size and never reads the end marker."""
    body = lzma.compress(data, format=lzma.FORMAT_ALONE, preset=6)
    if lzma.decompress(body, format=lzma.FORMAT_ALONE) != data:
        raise ValueError('LZMA round trip failed')
    return body[:5] + len(data).to_bytes(8, 'little') + body[13:]


def entry_from_trampoline(image):
    """kernel.img starts with lui k0,hi; addiu k0,k0,lo; jr k0 (to kernel_entry)."""
    w0, w1, w2 = struct.unpack_from('>3I', image)
    if w0 >> 16 != 0x3c1a or w1 >> 16 != 0x275a or w2 != 0x03400008:
        raise ValueError('kernel.img does not start with the k0 trampoline')
    return ((w0 & 0xffff) << 16) + struct.unpack('>h', struct.pack('>H', w1 & 0xffff))[0]


def build(image, name, text):
    kernel_entry = entry_from_trampoline(image)
    body = known_size_lzma(image)
    header = bytearray(64)
    struct.pack_into('>IIII', header, 0, MAGIC, LOAD, len(body), LOAD)
    struct.pack_into('>HB', header, 0x10, checksum_seed(body), 0x05)
    header[0x13:0x2c] = text.encode('ascii')[:0x19].ljust(0x19, b'\0')
    header[0x2c:0x38] = name.encode('ascii')[:0xb].ljust(0xc, b'\0')
    struct.pack_into('>II', header, 0x38, 0, FLASH_DEST)
    out = bytes(header) + body
    if len(out) > PARTITION:
        raise ValueError(f'image {len(out)} bytes exceeds the firmware partition {PARTITION}')
    return out, kernel_entry


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('kernel_dir', type=Path)
    p.add_argument('--out', type=Path, required=True)
    p.add_argument('--name', default='linux.img', help='up to 11 ASCII characters')
    p.add_argument('--text', default='own Linux 2.6.30.9')
    args = p.parse_args()
    image = (args.kernel_dir/'kernel.img').read_bytes()
    out, kernel_entry = build(image, args.name, args.text)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(out)
    info = {
        'kernel_img': str(args.kernel_dir/'kernel.img'), 'kernel_img_bytes': len(image),
        'kernel_img_sha256': hashlib.sha256(image).hexdigest(),
        'image': str(args.out), 'image_bytes': len(out), 'image_sha256': hashlib.sha256(out).hexdigest(),
        'image_md5': hashlib.md5(out).hexdigest(),
        'partition_bytes': PARTITION, 'free_bytes': PARTITION - len(out),
        'load': hex(LOAD), 'entry': hex(LOAD), 'kernel_entry_via_trampoline': hex(kernel_entry),
        'checksum_seed': hex(struct.unpack_from('>H', out, 0x10)[0]),
        'header_hex': out[:64].hex(),
    }
    args.out.with_suffix('.json').write_text(json.dumps(info, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({k: info[k] for k in ('image', 'image_bytes', 'free_bytes', 'image_md5',
                                            'kernel_entry_via_trampoline', 'checksum_seed')}, indent=1))


if __name__ == '__main__':
    main()
