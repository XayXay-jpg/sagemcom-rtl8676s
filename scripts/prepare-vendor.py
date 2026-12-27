"""Recorded host-build fixes for the pinned SDK; idempotent, no device access."""
from pathlib import Path
import argparse
import re


def write_changed(path, text):
    if path.read_text() != text:
        path.write_bytes(text.encode('utf-8'))


def prepare(root):
    normalized = 0
    marker = root / '.rtl8676-source-normalized'
    if not marker.exists():
        for p in root.rglob('*'):
            if p.is_symlink() or not p.is_file():
                continue
            raw = p.read_bytes()
            if b'\r\n' in raw and b'\0' not in raw:
                p.write_bytes(raw.replace(b'\r\n', b'\n'))
                normalized += 1
        marker.write_bytes(b'1\n')
    make = root / 'Makefile'
    raw = make.read_text()
    # GNU make 4 rejects a pattern and ordinary target sharing a rule.
    pattern = r'^(config %config|/ %/):([^\n]*\n)((?:\t[^\n]*\n)+)'
    def split(m):
        a, b = m[1].split()
        return a + ':' + m[2] + m[3] + b + ':' + m[2] + m[3]
    raw = re.sub(pattern, split, raw, flags=re.M)
    if (root / 'arch/rlx').exists():
        raw = raw.replace('\ninclude .config\n', '\n-include .config\n')
    write_changed(make, raw)
    libbb = root / 'include/libbb.h'
    if libbb.exists():
        raw = libbb.read_text()
        raw = raw.replace('#include "../../../../autoconf.h"',
                          '/* Standalone rootfs: vendor CLI authentication integration disabled. */')
        write_changed(libbb, raw)
    lineedit = root / 'libbb/lineedit.c'
    if lineedit.exists():
        # Line editing inserted UTF-8 bytes one by one; Backspace then echoed
        # lone 0x80-0x9F bytes, which a terminal takes as C1 controls (DCS,
        # CSI) and the serial console looked frozen. Accept ASCII only.
        raw = lineedit.read_text()
        raw = raw.replace("#define Isprint(c) ((c) >= ' ' && (c) != ((unsigned char)'\\233'))",
                          "#define Isprint(c) ((c) >= ' ' && (c) < 0x7f)")
        write_changed(lineedit, raw)
    telnetd = root / 'networking/telnetd.c'
    if telnetd.exists():
        # Realtek hard-disabled the /dev/ptmx (devpts) path; the legacy
        # /dev/ptyXX fallback finds no nodes: "all terminals in use".
        raw = telnetd.read_text()
        write_changed(telnetd, raw.replace('#if 0 //ENABLE_FEATURE_DEVPTS', '#if ENABLE_FEATURE_DEVPTS'))
    confdata = root / 'scripts/kconfig/confdata.c'
    if confdata.exists():
        raw = confdata.read_text()
        if 'SOURCE_DATE_EPOCH' not in raw:
            raw = raw.replace('time(&now);',
                              'if (getenv("SOURCE_DATE_EPOCH"))\n'
                              '\t\tnow = (time_t)strtol(getenv("SOURCE_DATE_EPOCH"), NULL, 10);\n'
                              '\telse\n\t\ttime(&now);')
            write_changed(confdata, raw)
    prom = root / 'arch/rlx/bsp/prom.c'
    if prom.exists():
        raw = prom.read_text()
        raw = raw.replace('strlcpy(arcs_cmdline, bootargs, sizeof(arcs_cmdline));',
                          '/* Experimental initramfs build: no TBS bootargs handoff assumed. */\n'
                          '    strlcpy(arcs_cmdline, CONFIG_CMDLINE, sizeof(arcs_cmdline));')
        raw = re.sub(r'^.*bootargs.*0x80001000.*$',
                     '    /* TBS bootargs intentionally unused. */', raw, flags=re.M)
        write_changed(prom, raw)
    bsp_make = root / 'arch/rlx/bsp/Makefile'
    if bsp_make.exists():
        raw = bsp_make.read_text()
        raw = raw.replace('obj-y += rtl8676_gpio.o rtl_usb_phy.o',
                          '# UART-only research build: board GPIO and USB omitted.')
        raw = raw.replace('obj-y += watchdog.o', 'obj-$(CONFIG_DEV_xDSL) += watchdog.o')
        write_changed(bsp_make, raw)
    timeconst = root / 'kernel/timeconst.pl'
    if timeconst.exists():
        raw = timeconst.read_text().replace('defined(@val)', '@val')
        write_changed(timeconst, raw)
    sysc = root / 'kernel/sys.c'
    if sysc.exists():
        raw = sysc.read_text()
        old = '#include <flash_layout_kernel.h>'
        new = '#ifdef CONFIG_MTD\n#include <flash_layout_kernel.h>\n#endif'
        if new not in raw:
            raw = raw.replace(old, new)
        write_changed(sysc, raw)
    netmake = root / 'drivers/net/Makefile'
    if netmake.exists():
        raw = netmake.read_text()
        # Vendor ethctl ioctls need the userspace autoconf.h; never built here
        # (with CONFIG_NET it would break the switch-core network build).
        raw = re.sub(r'^obj-y\s*\+=\s*ethctl_implement\.o\s*$',
                     'obj-$(CONFIG_RTL_VENDOR_ETHCTL) += ethctl_implement.o', raw, flags=re.M)
        raw = raw.replace('obj-$(CONFIG_NET) += ethctl_implement.o',
                          'obj-$(CONFIG_RTL_VENDOR_ETHCTL) += ethctl_implement.o')
        write_changed(netmake, raw)
    drivers = root / 'drivers/Makefile'
    if drivers.exists():
        raw = drivers.read_text()
        raw = re.sub(r'^obj-y\s*\+=\s*product/\s*$',
                     '# UART-only build: unavailable vendor product.o integration omitted.', raw, flags=re.M)
        write_changed(drivers, raw)
    # Switch-core driver: vendor -Werror trips on code for absent chips
    # (e.g. unused probeP0GigaRTL8367B for an external RTL8367B switch).
    for mk in sorted((root / 'drivers/net/rtl819x').glob('**/Makefile')):
        raw = mk.read_text()
        write_changed(mk, raw.replace(' -Werror', ''))
    swcore = root / 'drivers/net/rtl819x/Makefile'
    if swcore.exists():
        # Link stubs (sagemcom-rtl8676s-net.patch) for vendor ethctl and the
        # absent external RTL8367B switch.
        raw = swcore.read_text()
        if 'sagemcom-swcore-stubs.o' not in raw:
            write_changed(swcore, raw + '\nobj-y += sagemcom-swcore-stubs.o\n')
    cevt = root / 'arch/rlx/kernel/rlx-cevt.c'
    if cevt.exists():
        raw = cevt.read_text()
        block = ('\t{\n\t\t//7/13/06\' hrchen, for watchdog monitor\n'
                 '\t\textern int watchdog_enable;\n\t\textern void kick_watchdog(void);\n'
                 '\t\tif (watchdog_enable)\n\t\t\tkick_watchdog();\n\t}')
        if '#ifdef CONFIG_DEV_xDSL\n' + block not in raw:
            raw = raw.replace(block, '#ifdef CONFIG_DEV_xDSL\n' + block + '\n#endif')
        write_changed(cevt, raw)
    print('Normalized CRLF source files:', normalized, 'in', root)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('trees', nargs='+', type=Path)
    for tree in p.parse_args().trees:
        prepare(tree)
