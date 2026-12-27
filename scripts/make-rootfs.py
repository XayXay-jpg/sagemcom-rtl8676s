"""Deterministic newc initramfs, including device nodes without host root."""
import argparse
import os
from pathlib import Path
import posixpath
import stat


def newc(entries):
    out = bytearray()
    for ino, (name, mode, content, major, minor) in enumerate(entries, 1):
        raw = name.encode() + b'\0'
        fields = [ino, mode, 0, 0, 2 if stat.S_ISDIR(mode) else 1, 0, len(content), 0, 0, major, minor, len(raw), 0]
        out.extend(b'070701' + ''.join(f'{v:08x}' for v in fields).encode() + raw)
        out.extend(b'\0' * (-len(out) % 4))
        out.extend(content)
        out.extend(b'\0' * (-len(out) % 4))
    out.extend(b'\0' * (-len(out) % 512))
    return bytes(out)


APPLETS = ['sh', 'ash', 'mount', 'umount', 'ls', 'cat', 'echo', 'mkdir', 'uname', 'ps', 'cp', 'mv', 'rm',
           'chmod', 'sleep', 'true', 'false', 'dmesg', 'free', 'sync']


def applet_links(links):
    """busybox.links lines such as /usr/bin/vi -> relative symlink to bin/busybox."""
    out = {}
    for line in links.decode().split():
        path = line.strip('/')
        if not line.startswith('/') or path.count('/') not in (1, 2) or path == 'bin/busybox':
            continue
        out[path] = posixpath.relpath('bin/busybox', posixpath.dirname(path)).encode()
    return out


def build(busybox, hello, overlay, links=None, extra=(), extra_links=()):
    entries = []
    dirs = ['.', 'bin', 'sbin', 'etc', 'dev', 'dev/pts', 'proc', 'sys', 'tmp', 'usr', 'usr/bin', 'usr/sbin']
    if links is not None:   # networked rootfs (fw4+): udhcpc script directory
        dirs += ['usr/share', 'usr/share/udhcpc']
        if (overlay/'passwd').exists():   # fw5+: root user for SSH, dropbear state
            dirs += ['root', 'root/.ssh', 'var', 'var/run', 'etc/dropbear']
        if (overlay/'data-up.sh').exists():   # flash build: persistent /data mount point
            dirs += ['data']
    private = {'root': 0o700, 'root/.ssh': 0o700, 'etc/dropbear': 0o700, 'tmp': 0o1777}
    for name in dirs:
        entries.append((name, stat.S_IFDIR | private.get(name, 0o755), b'', 0, 0))
    for name, content, perm in [('bin/busybox', busybox, 0o755), ('usr/bin/hello', hello, 0o755),
                                ('init', (overlay/'init').read_bytes(), 0o755),
                                ('etc/inittab', (overlay/'inittab').read_bytes(), 0o644)]:
        entries.append((name, stat.S_IFREG | perm, content, 0, 0))
    if (overlay/'autorun.sh').exists():
        entries.append(('etc/autorun.sh', stat.S_IFREG | 0o755, (overlay/'autorun.sh').read_bytes(), 0, 0))
    if (overlay/'profile').exists():
        entries.append(('etc/profile', stat.S_IFREG | 0o644, (overlay/'profile').read_bytes(), 0, 0))
    if links is not None:
        for src, dest, perm in [('net-up.sh', 'etc/net-up.sh', 0o755),
                                ('data-up.sh', 'etc/data-up.sh', 0o755),
                                ('fw-update.sh', 'usr/sbin/fw-update', 0o755),
                                ('udhcpc.script', 'usr/share/udhcpc/default.script', 0o755),
                                ('passwd', 'etc/passwd', 0o644), ('group', 'etc/group', 0o644),
                                ('shells', 'etc/shells', 0o644),
                                ('authorized_keys', 'root/.ssh/authorized_keys', 0o600)]:
            if src == 'authorized_keys' and os.environ.get('KEYLESS') == '1':
                continue
            if (overlay/src).exists():
                entries.append((dest, stat.S_IFREG | perm, (overlay/src).read_bytes(), 0, 0))
    for dest, src in extra:
        entries.append((dest, stat.S_IFREG | 0o755, src.read_bytes(), 0, 0))
    for dest, target in extra_links:
        entries.append((dest, stat.S_IFLNK | 0o777, target.encode(), 0, 0))
    if links is None:   # historical order keeps earlier builds byte-identical
        symlinks = [('bin/' + a, b'busybox') for a in APPLETS]
    else:
        symlinks = sorted(applet_links(links).items())
    taken = {e[0] for e in entries}
    for name, target in symlinks:
        if name not in taken and name != 'sbin/init':
            entries.append((name, stat.S_IFLNK | 0o777, target, 0, 0))
    entries.append(('sbin/init', stat.S_IFLNK | 0o777, b'../bin/busybox', 0, 0))
    entries.append(('dev/console', stat.S_IFCHR | 0o600, b'', 5, 1))
    entries.append(('dev/null', stat.S_IFCHR | 0o666, b'', 1, 3))
    entries.append(('dev/tty', stat.S_IFCHR | 0o666, b'', 5, 0))
    entries.append(('dev/ttyS0', stat.S_IFCHR | 0o600, b'', 4, 64))
    if links is not None:   # pty master for telnetd/dropbear (devpts is mounted)
        entries.append(('dev/ptmx', stat.S_IFCHR | 0o666, b'', 5, 2))
        if (overlay/'passwd').exists():   # fw5+: SSH key entropy, flashread
            entries.append(('dev/mem', stat.S_IFCHR | 0o600, b'', 1, 1))
            entries.append(('dev/random', stat.S_IFCHR | 0o644, b'', 1, 8))
            entries.append(('dev/urandom', stat.S_IFCHR | 0o644, b'', 1, 9))
        if (overlay/'data-up.sh').exists():   # flash build: MTD char (90) / block (31) nodes
            for n in range(8):   # mtd0 = whole chip, then the cmdline partitions
                entries.append((f'dev/mtd{n}', stat.S_IFCHR | 0o600, b'', 90, 2*n))
                entries.append((f'dev/mtd{n}ro', stat.S_IFCHR | 0o400, b'', 90, 2*n + 1))
                entries.append((f'dev/mtdblock{n}', stat.S_IFBLK | 0o600, b'', 31, n))
    entries.append(('TRAILER!!!', 0, b'', 0, 0))
    return newc(entries)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--busybox', required=True, type=Path)
    p.add_argument('--hello', required=True, type=Path)
    p.add_argument('--overlay', required=True, type=Path)
    p.add_argument('--links', type=Path, help='busybox.links; default is the fixed minimal applet set')
    p.add_argument('--extra', action='append', default=[], metavar='DEST=SRC',
                   help='extra executable, e.g. usr/bin/kilo=out/kilo.elf')
    p.add_argument('--link', action='append', default=[], metavar='DEST=TARGET',
                   help='extra relative symlink, e.g. usr/sbin/dropbear=../bin/dropbearmulti')
    p.add_argument('--out', required=True, type=Path)
    args = p.parse_args()
    bindirs = ('bin', 'sbin', 'usr/bin', 'usr/sbin')
    extra, extra_links = [], []
    for item in args.extra:
        dest, _, src = item.partition('=')
        if not src or dest.startswith('/') or posixpath.dirname(dest) not in bindirs:
            p.error('--extra expects bin|sbin|usr/bin|usr/sbin/NAME=SRC')
        extra.append((dest, Path(src)))
    for item in args.link:
        dest, _, target = item.partition('=')
        if not target or dest.startswith('/') or target.startswith('/') or posixpath.dirname(dest) not in bindirs:
            p.error('--link expects bin|sbin|usr/bin|usr/sbin/NAME=RELATIVE_TARGET')
        extra_links.append((dest, target))
    links = args.links.read_bytes() if args.links else None
    args.out.write_bytes(build(args.busybox.read_bytes(), args.hello.read_bytes(), args.overlay, links,
                               extra, extra_links))
    print(args.out, args.out.stat().st_size)
