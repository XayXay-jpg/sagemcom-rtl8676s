#!/bin/sh
# Run in the isolated Linux build VM. Never accesses a router.
# The F@st 2304 ER core raises "Reserved instruction" on the RLX `absr` that
# RSDK -march=5281 code contains (first hardware boot, 2026-10-22). Build the
# kernel and BusyBox through a gcc wrapper that generates RLX4181 code (no
# absr) while the assembler still accepts the kernel's RLX5281 cp0/cp3 asm.
# Kernel patches: UART clock + chip_detect/absr emulation. Userspace: BusyBox
# (busybox-fw3.config: vi, line editing, tools), kilo editor, divtest.
# fw4: networking + integrated RLE0412 switch core (rtl819x, pure switch, eth0
# on ports 0-4), kernel-net.fragment + sagemcom-rtl8676s-net.patch.
# SSH started at boot, Dropbear 2022.83 (keys only, root
# authorized_keys from linux/rootfs), flashread (read-only flash via /dev/mem).
# Flash profile with key-only SSH and no Telnet service.
set -eu
export FLASH=1
project=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
work=${NOABSR_WORK:-"$HOME/rtl8676-noabsr-build"}
dest="$project/${NOABSR_DEST:-release-fw7}"
dropbear_v=2022.83
dropbear_sha=bc5a121ffbc94b5171ad5ebe01be42746d50aa797c9549a4639894a16749443b
key="$project/linux/rootfs/authorized_keys"
export KEYLESS=${KEYLESS:-0}
if [ "$KEYLESS" = 1 ]; then
    if [ -e "$key" ] || [ -L "$key" ]; then
        echo "Use a clean checkout without authorized_keys for KEYLESS=1" >&2
        exit 1
    fi
elif ! awk 'NF != 2 || $1 != "ssh-ed25519" {exit 1} END {if (NR != 1) exit 1}' "$key" || ! ssh-keygen -lf "$key" >/dev/null; then
    echo "Provide one comment-free Ed25519 public key (see README)" >&2
    exit 1
fi
mkdir "$work"
mkdir -p "$dest/binaries" "$dest/logs"
cp "$project/research/sdk.tar.gz" "$project/research/vendor-busybox.tar.gz" "$work/"
# Git versions use different gzip encoders. Pin the exact uncompressed archives.
verify_tar() {
    actual=$(gzip -dc "$work/$1.tar.gz" | sha256sum | cut -d' ' -f1)
    [ "$actual" = "$2" ] || { echo "Unexpected archive: $1" >&2; exit 1; }
}
verify_tar sdk c110628bebca25bf253162c29f10787837bca05cd629de87c3a0a16b28355993
verify_tar vendor-busybox d4759210e57e4c5b54698ce30b14444f995a169f6e594042ea7d0f658f51b8cf
sdk="$work/sdk"
mkdir "$sdk"
tar -xzf "$work/sdk.tar.gz" -C "$sdk"
tar -xzf "$work/vendor-busybox.tar.gz" -C "$sdk"
export RSDK_ROOT="$sdk/rsdk-1.5.6-5281-EB-2.6.30-0.9.30.3-110915"
export SDK_ROOT="$sdk/RTL8676xx"
export OUT_DIR="$work/output"
mkdir "$OUT_DIR"

# gcc wrapper: drop any -march, generate 4181 code, assemble as 5281.
# The real driver is mips-linux-xgcc; mips-linux-gcc forces -march=5281.
# The core also lacks a div->mflo interlock (fw2: wall clock 100x fast), so:
# -O2 instead of -Os (constant divisors become multiplies, no divu) and the
# divide-by-zero check (bnez+nop between divu and mflo, as in working BusyBox).
wrap="$work/noabsr-bin"
mkdir "$wrap"
# RSDK tools check the path they run from ("RSDK is corrupted" via symlink):
# exec each one by its real absolute path.
for tool in "$RSDK_ROOT"/bin/mips-linux-*; do
    printf '#!/bin/sh\nexec "%s" "$@"\n' "$tool" > "$wrap/$(basename "$tool")"
    chmod +x "$wrap/$(basename "$tool")"
done
cat > "$wrap/mips-linux-gcc" <<EOF
#!/bin/bash
args=()
for a in "\$@"; do
    case \$a in
    -march=*|-mcpu=*|-mno-check-zero-division|-mdivide-traps) ;;
    -Os) args+=(-O2) ;;
    *) args+=("\$a") ;;
    esac
done
exec "$RSDK_ROOT/bin/mips-linux-xgcc" -march=4181 -Wa,-march=5281 \\
    -mcheck-zero-division -mdivide-breaks "\${args[@]}"
EOF
chmod +x "$wrap/mips-linux-gcc"
export CROSS="$wrap/mips-linux-"

config="$work/kernel.config"
cat "$project/linux/configs/kernel-minimal.config" > "$config"
echo 'CONFIG_SAGEMCOM_F2304ER_UART_25MHZ=y' >> "$config"
# kernel-minimal.config lacked this: the kernel then took the little-endian
# byteorder/DWstruct while gcc emits big-endian code, so 64-bit shift helpers
# swapped words (wall clock 100x fast, sleep/alarm broken) and htonl etc. lied.
echo 'CONFIG_CPU_BIG_ENDIAN=y' >> "$config"
cat "$project/linux/configs/kernel-net.fragment" >> "$config"
# Flash build (FLASH=1): own MTD driver + JFFS2 /data. The flash fragment ends
# with its own CONFIG_CMDLINE (mtdparts), so it must come after the base one.
if [ "${FLASH:-0}" = 1 ]; then
    cat "$project/linux/configs/kernel-flash.fragment" >> "$config"
    export FLASH=1
fi
export SOURCE_DATE_EPOCH=0 TZ=UTC LC_ALL=C
export KERNEL_CONFIG="$config"
export KERNEL_PATCHES="$project/linux/patches/sagemcom-uart-clock.patch $project/linux/patches/sagemcom-rtl8676s-core.patch $project/linux/patches/sagemcom-rtl8676s-net.patch"
"$wrap/mips-linux-gcc" -static -EB -msoft-float -O2 -o "$OUT_DIR/hello.elf" "$project/src/hello.c"
# Extra static programs (no absr: same wrapper as the kernel/BusyBox).
flash_progs=""
[ "${FLASH:-0}" = 1 ] && flash_progs="mtderase hwconfig"
for prog in kilo divtest flashread $flash_progs; do
    "$wrap/mips-linux-gcc" -std=gnu99 -Os -static -EB -msoft-float -D_GNU_SOURCE -Wall \
        -o "$work/$prog-unstripped" "$project/linux/userspace/$prog/$prog.c" >> "$dest/logs/userspace.log" 2>&1
    "$wrap/mips-linux-strip" -o "$OUT_DIR/$prog.elf" "$work/$prog-unstripped"
done
# Dropbear: pinned upstream tarball kept in research/ (no zlib, no login records).
cp "$project/research/dropbear-$dropbear_v.tar.bz2" "$work/dropbear.tar.bz2"
printf '%s  %s\n' "$dropbear_sha" "$work/dropbear.tar.bz2" | sha256sum -c -
tar -xjf "$work/dropbear.tar.bz2" -C "$work"
(
    cd "$work/dropbear-$dropbear_v"
    CC="$wrap/mips-linux-gcc" AR="$wrap/mips-linux-ar" RANLIB="$wrap/mips-linux-ranlib" \
    CFLAGS="-std=gnu99 -O2 -EB -msoft-float" LDFLAGS="-static" \
    ./configure --host=mips-linux --disable-zlib --disable-lastlog --disable-utmp --disable-utmpx \
        --disable-wtmp --disable-wtmpx --disable-pututline --disable-pututxline --disable-harden
    make -j2 PROGRAMS="dropbear dropbearkey dbclient scp" MULTI=1 STATIC=1
) > "$dest/logs/dropbear.log" 2>&1
cp "$work/dropbear-$dropbear_v/dropbearmulti" "$work/dropbearmulti-unstripped"
"$wrap/mips-linux-strip" -o "$OUT_DIR/dropbearmulti.elf" "$work/dropbearmulti-unstripped"
export BUSYBOX_CONFIG="$project/linux/configs/busybox-fw3.config"
flash_extra=""
[ "${FLASH:-0}" = 1 ] && flash_extra="--extra usr/sbin/mtderase=$OUT_DIR/mtderase.elf --extra usr/sbin/hwconfig=$OUT_DIR/hwconfig.elf"
export ROOTFS_EXTRA="--extra usr/bin/kilo=$OUT_DIR/kilo.elf --extra usr/bin/divtest=$OUT_DIR/divtest.elf
    --extra usr/bin/flashread=$OUT_DIR/flashread.elf --extra usr/bin/dropbearmulti=$OUT_DIR/dropbearmulti.elf $flash_extra
    --link usr/sbin/dropbear=../bin/dropbearmulti --link usr/bin/dropbearkey=dropbearmulti
    --link usr/bin/dbclient=dropbearmulti --link usr/bin/ssh=dropbearmulti --link usr/bin/scp=dropbearmulti"
sh "$project/scripts/build-linux.sh" all > "$dest/logs/build.log" 2>&1
grep -qx 'CONFIG_SAGEMCOM_F2304ER_UART_25MHZ=y' "$OUT_DIR/kernel.config"
grep -qx 'CONFIG_CPU_BIG_ENDIAN=y' "$OUT_DIR/kernel.config"
grep -qx 'CONFIG_RTL_HW_PURE_SWITCH=y' "$OUT_DIR/kernel.config"
grep -qx 'CONFIG_COMPAT_NET_DEV_OPS=y' "$OUT_DIR/kernel.config"

# No absr may remain in the kernel. In BusyBox only uClibc's prebuilt
# __strtofpmax (libc.a is -march=5281) may keep it; the kernel emulates that.
od="$RSDK_ROOT/bin/mips-linux-objdump"
kabsr=$(grep -cP '\tabsr\t' "$OUT_DIR/kernel.objdump.txt" || true)
bb="$SDK_ROOT/src/opensource/busybox/busybox-1.6.1/busybox_unstripped"
for elf in "$bb" "$work/kilo-unstripped" "$work/divtest-unstripped" "$work/flashread-unstripped" \
    "$work/dropbearmulti-unstripped"; do
    "$od" -d "$elf" | awk '/^[0-9a-f]+ <.*>:$/{fn=$2} /\tabsr\t/{print fn}'
done > "$dest/logs/userspace-absr.txt"
echo "kernel absr: $kabsr; userspace absr in: $(sort -u "$dest/logs/userspace-absr.txt" | tr '\n' ' ')"
[ "$kabsr" -eq 0 ] || { echo 'absr left in kernel' >&2; exit 1; }
if grep -qv '^<__strtofpmax>:$' "$dest/logs/userspace-absr.txt"; then
    echo 'absr left in userspace outside __strtofpmax' >&2; exit 1
fi
# div->mflo distance report only: on hardware divtest read correct results
# at every gap (fw3, 2026-10-23), so this is no longer a build gate.
python3 "$project/scripts/check-div-hazard.py" "$OUT_DIR/kernel.objdump.txt" > "$dest/logs/div-hazard.txt" || true
for elf in "$bb" "$work/kilo-unstripped"; do
    "$od" -d "$elf" > "$work/$(basename "$elf").objdump"
done
python3 "$project/scripts/check-div-hazard.py" "$work/busybox_unstripped.objdump" "$work/kilo-unstripped.objdump" \
    >> "$dest/logs/div-hazard.txt" || true
grep ' with mflo' "$dest/logs/div-hazard.txt"
cp -a "$OUT_DIR/." "$dest/binaries/"
echo NOABSR_BUILD_COMPLETE
