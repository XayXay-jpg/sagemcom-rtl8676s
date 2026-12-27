"""Build RAMRX2 (raw kernel UART receiver) for one pinned kernel.img.

Offline only: never opens serial/network. Uses the installed LLVM toolchain.
    python tools/ramboot/build.py [--kernel-dir release-fw7/binaries]
"""
from pathlib import Path
import argparse
import os
import hashlib
import json
import lzma
import struct
import subprocess
import zlib

from capstone import Cs, CS_ARCH_MIPS, CS_MODE_MIPS32, CS_MODE_BIG_ENDIAN

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
LLVM = Path(os.environ['LLVM_BIN'])
SYNC_SHA = '1b13b3fb3f364fcf38bf84dc71638fda75c102f66db7a7088099a9698568af20'
# Receiver moved 0x80300000 -> 0x80400000 for fw6: with MTD+JFFS2 the kernel
# (incl. BSS, _end ~0x80304350) passed 0x80300000. Keep in sync with
# rawboot.c, rawboot-entry.S (stack/status) and rawboot.ld.
LOAD_BASE, RECEIVER_BASE, BOOTSTRAP_BASE = 0x80010000, 0x80400000, 0x80280000
CFLAGS = ['--target=mips-unknown-elf', '-march=mips32', '-mabi=32', '-EB', '-msoft-float',
          '-mno-abicalls', '-fno-pic', '-G0', '-ffreestanding', '-fno-builtin',
          '-fno-stack-protector', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-Os']


def sha(data):
    return hashlib.sha256(data).hexdigest()


def elf_info(elf):
    """Entry, PT_LOAD ranges and symbol-free facts from a big-endian ELF32."""
    if elf[:6] != b'\x7fELF\x01\x02':
        raise ValueError('Expected big-endian ELF32')
    entry, phoff = struct.unpack_from('>II', elf, 24)
    phentsize, phnum = struct.unpack_from('>HH', elf, 42)
    loads = []
    for i in range(phnum):
        kind, offset, vaddr, paddr, filesz, memsz = struct.unpack_from('>6I', elf, phoff + i*phentsize)
        if kind == 1 and memsz:
            loads.append((vaddr, filesz, memsz))
    return entry, loads


def text_section(path, out):
    subprocess.run([str(LLVM/'llvm-objcopy.exe'), '-O', 'binary', '--only-section=.text',
                    str(path), str(out)], check=True)
    return out.read_bytes()


def mnemonics(code, base):
    md = Cs(CS_ARCH_MIPS, CS_MODE_MIPS32 | CS_MODE_BIG_ENDIAN)
    md.skipdata = True
    return {i.mnemonic for i in md.disasm(code, base) if i.mnemonic != '.byte'}


def known_size_lzma(data):
    """LZMA-alone stream with the real size in the header (the loader rejects -1)."""
    body = lzma.compress(data, format=lzma.FORMAT_ALONE, preset=6)
    return body[:5] + len(data).to_bytes(8, 'little') + body[13:]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    default = ROOT/'release-fw7/binaries'
    p.add_argument('--kernel-dir', type=Path, default=default)
    args = p.parse_args()
    kdir = args.kernel_dir.resolve()
    for path in (kdir, HERE):
        str(path).encode('ascii')
        if any(c in str(path) for c in ("'", "%", "\n", "\r")) or len(str(path)) > 160:
            raise ValueError("Use a short plain ASCII path without quotes or percent signs")
    image, elf = (kdir/'kernel.img').read_bytes(), (kdir/'kernel.elf').read_bytes()
    entry, loads = elf_info(elf)
    if loads[0][0] != LOAD_BASE:
        raise ValueError('kernel.img is not linked at 0x80010000')
    memory_end = max(v + m for v, f, m in loads)
    if LOAD_BASE + len(image) > memory_end or memory_end > RECEIVER_BASE:
        raise ValueError('Kernel footprint overlaps the receiver')
    md = Cs(CS_ARCH_MIPS, CS_MODE_MIPS32 | CS_MODE_BIG_ENDIAN)
    first = [f'{i.mnemonic} {i.op_str}' for i in md.disasm(image[:16], LOAD_BASE)]
    high, low = (entry + 0x8000) >> 16, entry & 0xffff
    low = low - 0x10000 if low >= 0x8000 else low
    expected = [f'lui $k0, 0x{high:x}', f'addiu $k0, $k0, {low:#x}' if low >= 0 else f'addiu $k0, $k0, -{-low:#x}',
                'jr $k0', 'nop ']
    if first != expected:
        raise ValueError(f'Unexpected kernel trampoline: {first}')

    padded = (len(image) + 127)//128*128
    crc = zlib.crc32(image)
    (HERE/'kernel-image.h').write_text(
        f'#define IMAGE_SIZE {len(image)}u\n#define IMAGE_PADDED {padded}u\n'
        f'#define IMAGE_CRC32 0x{crc:08x}u\n', encoding='ascii')
    commands = [
        [str(LLVM/'clang.exe'), *CFLAGS, '-c', 'rawboot-entry.S', '-o', 'rawboot-entry.o'],
        [str(LLVM/'clang.exe'), *CFLAGS, '-Wall', '-Wextra', '-Werror', '-c', 'rawboot.c', '-o', 'rawboot.o'],
        [str(LLVM/'ld.lld.exe'), '-m', 'elf32btsmip', '-T', 'rawboot.ld',
         'rawboot-entry.o', 'rawboot.o', '-o', 'rawboot.elf'],
        [str(LLVM/'llvm-objcopy.exe'), '-O', 'binary', 'rawboot.elf', 'rawboot.bin'],
    ]
    for command in commands:
        subprocess.run(command, cwd=HERE, check=True)
    body = (HERE/'rawboot.bin').read_bytes()
    packed = known_size_lzma(body)
    (HERE/'rawboot.lzma').write_bytes(packed)
    if BOOTSTRAP_BASE + len(packed) > RECEIVER_BASE:
        raise ValueError('Bootstrap overlaps receiver')

    symbols = dict()
    for line in subprocess.check_output([str(LLVM/'llvm-nm.exe'), str(HERE/'rawboot.elf')], text=True).splitlines():
        value, _, name = line.split()
        symbols[name] = int(value, 16)
    if symbols.get('_start') != RECEIVER_BASE:
        raise ValueError('rawboot.ld/rawboot-entry.S base differs from RECEIVER_BASE')
    sync = symbols['rawboot_cache_sync'] - RECEIVER_BASE
    if sha(body[sync:sync+32]) != SYNC_SHA:
        raise ValueError('Cache sync differs from the loader routine at 80f02440')

    # Every instruction must also occur in the RSDK -march=5281 kernel .text.
    allowed = mnemonics(text_section(kdir/'kernel.elf', HERE/'kernel-text.tmp'), LOAD_BASE)
    (HERE/'kernel-text.tmp').unlink()
    used = mnemonics(text_section(HERE/'rawboot.elf', HERE/'rawboot-text.tmp'), RECEIVER_BASE)
    (HERE/'rawboot-text.tmp').unlink()
    if used - allowed:
        raise ValueError('Instructions absent from RSDK 5281 kernel: ' + ', '.join(sorted(used - allowed)))

    words = packed + b'\0'*(-len(packed) % 4)
    bootstrap = [f'w 0x{BOOTSTRAP_BASE+i:08x} 0x{int.from_bytes(words[i:i+4], "big"):08x}'
                 for i in range(0, len(words), 4)]
    (HERE/'rawboot-bootstrap.txt').write_text('\n'.join(bootstrap) + '\n', encoding='ascii')
    # Parameters for teraterm-ramboot.ttl (it `include`s this file).
    windows_kernel = str((kdir/'kernel.img').resolve()).replace('/', '\\')
    (HERE/'teraterm-params.ttl').write_text(
        f"; Generated by build.py for {kdir.relative_to(ROOT).as_posix()}; do not edit.\r\n"
        f"KERNEL = '{windows_kernel}'\r\nKERNEL_SIZE = {len(image)}\r\n"
        f"W_COMMANDS = {len(bootstrap)}\r\nREADY = 'RAMRX2 READY {len(image):08x} {crc:08x}'\r\n"
        f"RUN = 'run 0x{BOOTSTRAP_BASE:08x} 0x{RECEIVER_BASE:08x}'\r\n",
        encoding='ascii', newline='')
    template = (HERE/'ramboot.ttl.in').read_text(encoding='ascii')
    macro = template.replace('@DIR@', str(HERE))
    (HERE/'ramboot.ttl').write_text(macro, encoding='ascii', newline='\r\n')
    result = {
        'kernel_dir': kdir.relative_to(ROOT).as_posix(), 'kernel_img_bytes': len(image),
        'kernel_img_sha256': sha(image), 'kernel_img_crc32': f'{crc:08x}', 'padded_bytes': padded,
        'packets': padded//128, 'kernel_entry': hex(entry), 'kernel_memory_end': hex(memory_end),
        'trampoline': first, 'receiver_base': hex(RECEIVER_BASE), 'bootstrap_base': hex(BOOTSTRAP_BASE),
        'receiver_bytes': len(body), 'receiver_sha256': sha(body), 'lzma_bytes': len(packed),
        'lzma_sha256': sha(packed), 'bootstrap_w_commands': len(bootstrap),
        'run_command': f'run 0x{BOOTSTRAP_BASE:08x} 0x{RECEIVER_BASE:08x}',
        'symbols': {k: hex(v) for k, v in sorted(symbols.items()) if k.startswith(('_start', 'rawboot'))},
        'instructions_used': sorted(used), 'cache_sync_matches_loader_80f02440': True,
        'compiler': subprocess.check_output([str(LLVM/'clang.exe'), '--version'], text=True).splitlines()[0],
        'hardware_tested': False}
    (HERE/'build.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({k: result[k] for k in ('kernel_dir', 'kernel_img_bytes', 'packets', 'receiver_bytes',
                                              'lzma_bytes', 'bootstrap_w_commands', 'instructions_used')}, indent=1))


if __name__ == '__main__':
    main()
