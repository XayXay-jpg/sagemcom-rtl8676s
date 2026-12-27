"""Static ELF/artifact validation. Does not certify CPU or board compatibility."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import zlib


def check_elf(data):
    if data[:7] != b'\x7fELF\x01\x02\x01' or len(data) < 52:
        raise ValueError('Expected ELF32 big endian version 1')
    h = struct.unpack('>HHIIIIIHHHHHH', data[16:52])
    kind, machine, version, entry, phoff, shoff, flags, ehsize, phsize, phnum, shsize, shnum, shstr = h
    if kind != 2 or machine != 8 or version != 1 or ehsize != 52:
        raise ValueError('Expected MIPS executable ELF32 header')
    if entry % 4 or phsize != 32 or shsize != 40 or not shnum or shstr >= shnum:
        raise ValueError('Invalid ELF table sizes or entry alignment')
    if flags & 0xf0000000 or flags & 0x06000000:
        raise ValueError('Unexpected ISA revision or compressed MIPS instruction encoding')
    if phoff + phsize * phnum > len(data) or shoff + shsize * shnum > len(data):
        raise ValueError('ELF table out of bounds')
    loads, interpreter = [], False
    for i in range(phnum):
        p = struct.unpack_from('>8I', data, phoff + i*phsize)
        typ, offset, va, pa, filesz, memsz, perm, align = p
        if offset + filesz > len(data) or (typ == 1 and filesz > memsz):
            raise ValueError('ELF segment out of bounds')
        if align > 1 and (align & (align-1) or (va-offset) % align):
            raise ValueError('ELF segment alignment mismatch')
        if typ == 1:
            if va + memsz > 0x100000000 or pa + memsz > 0x100000000:
                raise ValueError('ELF segment address wrap')
            for old in loads:
                if memsz and old[5] and (max(va, old[2]) < min(va+memsz, old[2]+old[5]) or
                                       max(pa, old[3]) < min(pa+memsz, old[3]+old[5])):
                    raise ValueError('Overlapping ELF LOAD memory ranges')
            loads.append(p)
        if typ == 3:
            interpreter = True
    if not any(p[2] <= entry < p[2] + p[4] and p[6] & 1 for p in loads):
        raise ValueError('Entry is outside executable file-backed LOAD segments')
    sections = []
    for i in range(shnum):
        s = struct.unpack_from('>10I', data, shoff + i*shsize)
        sections.append(s)
        _, typ, _, address, offset, size, _, _, align, _ = s
        if typ != 8 and offset + size > len(data):
            raise ValueError('ELF section out of bounds')
        if align > 1 and (align & (align-1) or address % align):
            raise ValueError('ELF section alignment mismatch')
        if s[2] & 2 and size:
            if typ in (4, 9):
                raise ValueError('Allocated runtime relocations are unsupported')
            if address + size > 0x100000000:
                raise ValueError('ELF allocated section address wrap')
            owners = [p for p in loads if p[2] <= address and address+size <= p[2]+p[5]]
            if len(owners) != 1:
                raise ValueError('Allocated ELF section outside LOAD memory')
            p = owners[0]
            if typ != 8 and (offset-address != p[1]-p[2] or offset+size > p[1]+p[4]):
                raise ValueError('Allocated ELF section differs from LOAD file mapping')
            for old in sections[:-1]:
                if old[2] & 2 and old[5] and max(address, old[3]) < min(address+size, old[3]+old[5]):
                    raise ValueError('Overlapping allocated ELF sections')
    # O32 is encoded in ABI flags 0x1000; some vendor ELF uses implicit O32=0.
    if flags & 0xf000 not in (0, 0x1000) or flags & 0x60:
        raise ValueError('ELF ABI is not O32')
    entry_symbol = None
    embedded_rootfs = None
    shnames = sections[shstr]
    if shnames[1] != 3:
        raise ValueError('ELF section-name table must be STRTAB')
    shstrings = data[shnames[4]:shnames[4]+shnames[5]]
    for s in sections:
        if s[0] >= len(shstrings):
            raise ValueError('ELF section name out of bounds')
        end = shstrings.find(b'\0', s[0])
        if end < 0:
            raise ValueError('Unterminated ELF section name')
        if shstrings[s[0]:end] == b'.init.ramfs':
            blob = data[s[4]:s[4]+s[5]]
            if blob.startswith(b'\x1f\x8b'):
                decoder = zlib.decompressobj(31)
                unpacked = decoder.decompress(blob, 0x800001)
                if not decoder.eof or len(unpacked) > 0x800000:
                    raise ValueError('Invalid/oversized embedded gzip initramfs')
            else:
                unpacked = blob
            if not unpacked.startswith(b'070701'):
                raise ValueError('Expected embedded newc initramfs')
            embedded_rootfs = {'size': len(unpacked), 'sha256': hashlib.sha256(unpacked).hexdigest(),
                               'elf_offset': s[4], 'compressed_size': s[5]}
    for s in sections:
        if s[1] != 2:
            continue
        if s[9] != 16 or s[5] % 16 or s[6] >= shnum:
            raise ValueError('Invalid ELF symbol table')
        strings = sections[s[6]]
        names = data[strings[4]:strings[4]+strings[5]]
        for pos in range(s[4], s[4]+s[5], 16):
            name, value, _, _, _, index = struct.unpack_from('>IIIBBH', data, pos)
            if name >= len(names):
                raise ValueError('ELF symbol name out of bounds')
            end = names.find(b'\0', name)
            if end < 0:
                raise ValueError('Unterminated ELF symbol name')
            if names[name:end] == b'kernel_entry' and index:
                entry_symbol = hex(value)
    return {'entry': hex(entry), 'elf_flags': hex(flags), 'machine': 'MIPS',
            'class': 'ELF32', 'endian': 'big', 'abi': 'O32',
            'load_segments': len(loads), 'dynamic_interpreter': interpreter,
            'load_min': hex(min(p[2] for p in loads)),
            'memory_end': hex(max(p[2] + p[5] for p in loads)),
            'kernel_entry_symbol': entry_symbol, 'embedded_rootfs': embedded_rootfs}


def check_raw_image(elf, raw):
    """Compare every byte of this project's single-LOAD freestanding images.

    BSS/stack are described by memsz, not stored in the raw file. This only
    models the linker output; it is not a model of the board's bootloader.
    """
    info = check_elf(elf)
    phoff = struct.unpack_from('>I', elf, 28)[0]
    phnum = struct.unpack_from('>H', elf, 44)[0]
    loads = [struct.unpack_from('>8I', elf, phoff+i*32) for i in range(phnum)]
    loads = [p for p in loads if p[0] == 1]
    if len(loads) != 1 or loads[0][2] != loads[0][3] or info['dynamic_interpreter']:
        raise ValueError('Raw comparison requires one identity-mapped static LOAD')
    _, offset, _, _, filesz, _, _, _ = loads[0]
    if not filesz or raw != elf[offset:offset+filesz]:
        raise ValueError('Raw image differs from ELF LOAD bytes or length')
    return {'status': 'PASS', 'bytes_compared': filesz}


def verify_artifacts(directory):
    files = {}
    for path in sorted(directory.iterdir()):
        if not path.is_file() or path.name in ('SHA256SUMS', 'build-manifest.json'):
            continue
        if path.name.casefold().startswith('firmware'):
            raise ValueError('Firmware containers are prohibited in this experimental build')
        data = path.read_bytes()
        item = {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
        if path.suffix == '.elf':
            item.update(check_elf(data))
        if path.name == 'rootfs.img' and (not data.startswith(b'070701') or len(data) > 0x800000):
            raise ValueError('Expected newc initramfs <=8 MiB')
        if path.name == 'kernel.img' and not 0 < len(data) <= 0x800000:
            raise ValueError('Unexpected experimental kernel image size')
        files[path.name] = item
    required = {'hello.elf', 'busybox.elf', 'rootfs.img', 'kernel.elf', 'kernel.img'}
    if not required <= files.keys():
        raise ValueError('Required compiled artifacts missing')
    check_raw_image((directory / 'kernel.elf').read_bytes(), (directory / 'kernel.img').read_bytes())
    if files['hello.elf']['dynamic_interpreter']:
        raise ValueError('Expected a static hello executable')
    if 'kernel.elf' in files:
        kernel = files['kernel.elf']
        if kernel['entry'] != kernel['kernel_entry_symbol'] or kernel['load_min'] != '0x80010000' or int(kernel['memory_end'], 16) > 0x81000000 or kernel['dynamic_interpreter']:
            raise ValueError('Experimental kernel exceeds configured lower 16 MiB / unexpected entry')
        embedded = kernel['embedded_rootfs']
        if not embedded or 'rootfs.img' not in files or embedded['sha256'] != files['rootfs.img']['sha256']:
            raise ValueError('Kernel embedded initramfs differs from verified rootfs.img')
        elf = (directory / 'kernel.elf').read_bytes()
        blob = elf[embedded['elf_offset']:embedded['elf_offset']+embedded['compressed_size']]
        if 'kernel.img' not in files or blob not in (directory / 'kernel.img').read_bytes():
            raise ValueError('Raw kernel image is missing the verified initramfs')
    manifest = {'status': 'NOT FLASH SAFE', 'static_validation': 'PASS',
                'hardware': 'UNTESTED_ON_HARDWARE', 'firmware_header': 'UNKNOWN',
                'target': {'compiler': 'Realtek RSDK-1.5.6p2 GCC 4.4.6', 'cpu_selection': '4181 with 5281 assembler',
                           'endian': 'big', 'abi': 'O32', 'float': 'soft', 'physical_cpu': 'RTL8676S',
                           'default_uart': 'UART1'},
                'sdk_commit': '258cd6120e1789633ec2cbbc45d1a1412b4e1055',
                'flash_boundaries': 'Pre-packaging ELF checks only', 'files': files}
    (directory / 'build-manifest.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    sums = ''.join(v['sha256'] + '  ' + n + '\n' for n, v in files.items())
    (directory / 'SHA256SUMS').write_text(sums, encoding='ascii')
    print(json.dumps(manifest, indent=2))
    return manifest


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--artifacts', required=True, type=Path)
    args = p.parse_args()
    verify_artifacts(args.artifacts)
