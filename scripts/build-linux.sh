#!/bin/sh
# Experimental source build only. Never uploads to hardware.
set -eu
project=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
: "${RSDK_ROOT:?Set RSDK_ROOT}"
: "${SDK_ROOT:?Set SDK_ROOT to extracted RTL8676xx}"
export PATH="$RSDK_ROOT/bin:$PATH" LC_ALL=C SOURCE_DATE_EPOCH=0 TZ=UTC
export KBUILD_BUILD_TIMESTAMP='Thu Jan 1 00:00:00 UTC 1970' KBUILD_BUILD_USER=builder KBUILD_BUILD_HOST=rtl8676-build KBUILD_BUILD_VERSION=1
cross=${CROSS:-"$RSDK_ROOT/bin/mips-linux-"}
out=${OUT_DIR:-"$project/output"}
mkdir -p "$out"
out=$(CDPATH= cd -- "$out" && pwd)
busy="$SDK_ROOT/src/opensource/busybox/busybox-1.6.1"
kernel="$SDK_ROOT/src/kernel/linux-2.6.30.9"
case ${1:-all} in
rootfs) python3 "$project/scripts/prepare-vendor.py" "$busy" ;;
kernel) python3 "$project/scripts/prepare-vendor.py" "$kernel" ;;
all) python3 "$project/scripts/prepare-vendor.py" "$busy" "$kernel" ;;
*) echo 'Expected all, rootfs or kernel' >&2; exit 2 ;;
esac
case ${1:-all} in
rootfs|all)
    cd "$busy"
    make distclean
    cp "${BUSYBOX_CONFIG:-$project/linux/configs/busybox-minimal.config}" .config
    yes '' | make oldconfig CROSS_COMPILE="$cross"
    make -j2 CROSS_COMPILE="$cross" EXTRA_CFLAGS='-march=5281 -EB -mabi=32 -msoft-float' busybox
    cp busybox "$out/busybox.elf"
    cp .config "$out/busybox.config"
    # Applet symlinks follow the configured applets; extra files: dest=src.
    make busybox.links
    cp busybox.links "$out/busybox.links"
    # shellcheck disable=SC2086
    python3 "$project/scripts/make-rootfs.py" --busybox "$out/busybox.elf" --hello "$out/hello.elf" \
        --overlay "$project/linux/rootfs" --links "$out/busybox.links" ${ROOTFS_EXTRA:-} --out "$out/rootfs.img"
    python3 "$project/scripts/validate-rootfs.py" "$out/rootfs.img"
    ;;
esac
case ${1:-all} in
kernel|all)
    cd "$kernel"
    # Use a fresh SDK extraction for a clean build. Vendor mrproper descends
    # into omitted proprietary VoIP sources and fails before configuration.
    cp "$out/rootfs.img" rootfs.cpio
    # Optional board patches (fresh SDK tree only) and an alternative config.
    for patch in ${KERNEL_PATCHES:-}; do patch -p1 --forward < "$patch"; done
    # Flash build: overlay the own MTD subsystem (replaces binary drivers/mtd).
    if [ "${FLASH:-0}" = 1 ]; then
        python3 "$project/scripts/integrate-flash.py" "$kernel" "$project"
    fi
    cp "${KERNEL_CONFIG:-$project/linux/configs/kernel-minimal.config}" .config
    yes '' | make ARCH=rlx CROSS_COMPILE="$cross" oldconfig
    make -j2 ARCH=rlx CROSS_COMPILE="$cross" BUILDDIR="$kernel" vmlinux
    cp vmlinux "$out/kernel.elf"
    "${cross}objcopy" -O binary vmlinux "$out/kernel.img"
    cp .config "$out/kernel.config"
    "${cross}readelf" -h -l -S -A vmlinux > "$out/kernel.readelf.txt"
    "${cross}objdump" -dr vmlinux > "$out/kernel.objdump.txt"
    "${cross}nm" -n vmlinux > "$out/kernel.symbols.txt"
    "${cross}size" vmlinux
    ;;
esac
python3 "$project/scripts/verify-image.py" --artifacts "$out"
