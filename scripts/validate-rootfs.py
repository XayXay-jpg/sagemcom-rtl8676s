"""Validate complete newc archive and required initramfs files/device nodes."""
from pathlib import Path
import stat
import argparse
import posixpath


def parse_archive(data):
    """Strict subset emitted by make-rootfs, never extracts files on the host."""
    if len(data) > 0x800000 or len(data) % 512:
        raise ValueError('Expected initramfs <=8 MiB, padded to 512 bytes')
    pos, entries = 0, {}
    while True:
        if data[pos:pos+6] != b'070701' or pos + 110 > len(data):
            raise ValueError('Invalid/truncated newc header')
        fields = [int(data[pos+6+i*8:pos+14+i*8], 16) for i in range(13)]
        _, mode, uid, gid, nlink, mtime, size, dmajor, dminor, rmajor, rminor, namesz, checksum = fields
        pos += 110
        rawname = data[pos:pos+namesz]
        if namesz < 2 or len(rawname) != namesz or not rawname.endswith(b'\0') or b'\0' in rawname[:-1]:
            raise ValueError('Invalid newc filename')
        name = rawname[:-1].decode()
        if (name in entries or name.startswith('/') or '\\' in name or ':' in name or
                posixpath.normpath(name) != name or '..' in name.split('/') or
                any(ord(c) < 32 for c in name)):
            raise ValueError('Duplicate or unsafe newc path')
        if any(data[pos+namesz:(pos+namesz+3) & ~3]):
            raise ValueError('Nonzero newc filename padding')
        pos = (pos + namesz + 3) & ~3
        body = data[pos:pos+size]
        if len(body) != size:
            raise ValueError('Truncated newc body')
        if any(data[pos+size:(pos+size+3) & ~3]):
            raise ValueError('Nonzero newc body padding')
        pos = (pos + size + 3) & ~3
        if pos > len(data) or uid or gid or mtime or dmajor or dminor or checksum:
            raise ValueError('Expected deterministic root-owned initramfs')
        if name == 'TRAILER!!!':
            if size or mode or any(data[pos:]):
                raise ValueError('Nonzero data after newc trailer')
            break
        if stat.S_IFMT(mode) not in (stat.S_IFREG, stat.S_IFDIR, stat.S_IFLNK, stat.S_IFCHR, stat.S_IFBLK):
            raise ValueError('Unsupported initramfs file type')
        if mode & 0o6000 or nlink != (2 if stat.S_ISDIR(mode) else 1):
            raise ValueError('Unexpected privileged mode or hard link')
        isdev = stat.S_ISCHR(mode) or stat.S_ISBLK(mode)
        if stat.S_ISDIR(mode) or isdev:
            if body:
                raise ValueError('Directory/device must have empty body')
        if not isdev and (rmajor or rminor):
            raise ValueError('Unexpected device number')
        if name != '.':
            parent = posixpath.dirname(name) or '.'
            if parent not in entries or not stat.S_ISDIR(entries[parent][0]):
                raise ValueError('Parent must already exist as a directory')
        entries[name] = (mode, body, rmajor, rminor)
    devices = {'dev/console': (5, 1), 'dev/null': (1, 3), 'dev/tty': (5, 0), 'dev/ttyS0': (4, 64),
               'dev/ptmx': (5, 2), 'dev/mem': (1, 1), 'dev/random': (1, 8), 'dev/urandom': (1, 9)}
    # Flash build: MTD char (90, mtdN = 2N, mtdNro = 2N+1) and mtdblock (31, N), N < 8.
    for n in range(8):
        devices[f'dev/mtd{n}'] = (90, 2*n)
        devices[f'dev/mtd{n}ro'] = (90, 2*n + 1)
    blocks = {f'dev/mtdblock{n}': (31, n) for n in range(8)}
    for name, (mode, body, major, minor) in entries.items():
        if stat.S_ISCHR(mode) and devices.get(name) != (major, minor):
            raise ValueError('Unexpected device node: ' + name)
        if stat.S_ISBLK(mode) and blocks.get(name) != (major, minor):
            raise ValueError('Unexpected block device node: ' + name)
        if stat.S_ISLNK(mode):
            target = body.decode()
            if not target or target.startswith('/') or '\\' in target or '\0' in target:
                raise ValueError('Invalid symlink target')
            target = posixpath.normpath(posixpath.join(posixpath.dirname(name), target))
            if target not in entries or not stat.S_ISREG(entries[target][0]):
                raise ValueError('Symlink must resolve directly to an existing regular file')
    return entries


def validate(data):
    entries = parse_archive(data)
    for name in ['bin/busybox', 'usr/bin/hello', 'init', 'etc/inittab', 'dev/console', 'proc', 'sys', 'tmp', 'bin/sh', 'sbin/init']:
        if name not in entries:
            raise ValueError('Missing rootfs entry: ' + name)
    for name in ['bin/busybox', 'usr/bin/hello']:
        mode, body, _, _ = entries[name]
        if not stat.S_ISREG(mode) or not mode & 0o111 or not body.startswith(b'\x7fELF\x01\x02'):
            raise ValueError('Expected executable big endian ELF: ' + name)
    for name, dev in [('dev/console', (5, 1)), ('dev/null', (1, 3)), ('dev/tty', (5, 0)), ('dev/ttyS0', (4, 64))]:
        mode, _, major, minor = entries.get(name, (0, b'', 0, 0))
        if not stat.S_ISCHR(mode) or (major, minor) != dev:
            raise ValueError('Invalid /' + name)
    for name in ('.', 'proc', 'sys', 'tmp', 'dev', 'dev/pts'):
        if name not in entries or not stat.S_ISDIR(entries[name][0]):
            raise ValueError('Missing mount directory: ' + name)
    for name, target in [('bin/sh', b'busybox'), ('sbin/init', b'../bin/busybox')]:
        mode, body, _, _ = entries[name]
        if not stat.S_ISLNK(mode) or body != target:
            raise ValueError('Invalid rootfs symlink: ' + name)
    if not stat.S_ISREG(entries['init'][0]) or not entries['init'][0] & 0o111 or not entries['init'][1].startswith(b'#!/bin/sh\n') or b'\r' in entries['init'][1]:
        raise ValueError('Invalid init script')
    return {'entries': len(entries), 'size': len(data), 'status': 'PASS'}


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('image', type=Path)
    args = p.parse_args()
    print(validate(args.image.read_bytes()))
