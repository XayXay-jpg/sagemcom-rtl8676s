"""Overlay the own MTD subsystem onto the vendor kernel tree (VM build only).

The vendor drivers/mtd ships only binary .lib objects bound to TBS; this
replaces that directory with the vanilla 2.6.30.9 MTD core, command-line
partitions, char/block layers and the own rtl8676-sf driver, all as .c so the
kernel has no proprietary flash blob and no absr. JFFS2 (fs/jffs2) is already
full source in the vendor tree.

Idempotent. Called by noabsr-build.sh when FLASH=1, after prepare-vendor.py.

    python integrate-flash.py <kernel-tree> <project-root>
"""
import shutil
import subprocess
import sys
from pathlib import Path


def main():
    kernel = Path(sys.argv[1])
    project = Path(sys.argv[2])
    mtd = kernel / 'drivers/mtd'
    src = project / 'linux/mtd'

    # 1. Remove the vendor binary MTD objects and TBS-bound subdirs so the
    #    build cannot pull in the .lib blobs or the missing flash_table.
    for pat in ('*.lib', '*.o'):
        for f in mtd.glob(pat):
            f.unlink()
    for sub in ('chips', 'maps', 'mtd_tbs', 'devices', 'lpddr', 'nand',
                'onenand', 'tests', 'ubi'):
        d = mtd / sub
        if d.exists():
            shutil.rmtree(d)

    # 2. Drop in the vanilla core .c and the own driver.
    archive = project / 'research/linux-2.6.30.9.tar.xz'
    digest = '2563217ad0b85880acae42cab3e74043168eef776ed3e53b0a44f9bc3790e5ea'
    subprocess.run(['sha256sum', '-c', '-'], input=f'{digest}  {archive}\n', text=True, check=True)
    names = "cmdlinepart.c internal.h mtd_blkdevs.c mtdbdi.c mtdblock.c mtdchar.c mtdcore.c mtdcore.h mtdpart.c mtdsuper.c".split()
    subprocess.run(['tar', '-xJf', archive, '-C', mtd, '--strip-components=3',
                    *['linux-2.6.30.9/drivers/mtd/' + n for n in names]], check=True)
    for name in ('rtl8676_sf.c', 'rtl8676_sf_core.c', 'rtl8676_sf_ids.c',
                 'rtl8676_sf_core.h'):
        shutil.copy2(src / name, mtd / name)

    # 3. Replace the vendor Makefile/Kconfig with the minimal .o-based ones.
    shutil.copy2(src / 'Makefile.mtd', mtd / 'Makefile')
    shutil.copy2(src / 'Kconfig.mtd', mtd / 'Kconfig')

    # 4. The vendor kernel/sys.c pulls in <flash_layout_kernel.h> and
    #    kernel_image_update() from the removed TBS layer. prepare-vendor.py
    #    already guards the include with CONFIG_MTD; here, with CONFIG_MTD on
    #    but no TBS, stub the auto-reflash on reboot (we never self-flash).
    sysc = kernel / 'kernel/sys.c'
    raw = sysc.read_text()
    raw = raw.replace('#include <flash_layout_kernel.h>',
                      '/* TBS flash layout removed: own MTD driver, no auto-reflash. */')
    raw = raw.replace('if(0 == sys_access("/var/image.img", 0))',
                      'if (0) /* no TBS kernel_image_update in own firmware */')
    raw = raw.replace('kernel_image_update(0);', '{}')
    sysc.write_text(raw)

    print('integrate-flash: MTD overlaid into', mtd)


if __name__ == '__main__':
    main()
