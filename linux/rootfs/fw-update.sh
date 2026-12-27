#!/bin/sh
# Write a firmware image (VERIWAVE application image, magic a0000003) into the
# "firmware" MTD partition and verify it. The loader and the configs are never
# touched (other partitions; the flash driver also refuses them).
#
#   fw-update [-y] FILE [MD5]
#
#   FILE   our image (fw-app.bin) or the stock one (stock-firmware-mtd2.bin)
#   MD5    expected md5 of FILE; if given, a mismatch aborts before erasing
#   -y     do not ask for confirmation
#
# Between the erase and the end of the write the router can not boot by
# itself. If power is lost then, recovery may require ESC at power-on, a boot
# over UART (RAMRX2) and another update.
#
# Test hooks (VM only): MTD_SYSFS, MTD_DEV_DIR, MTDERASE.

MTD_SYSFS=${MTD_SYSFS:-/sys/class/mtd}
MTD_DEV_DIR=${MTD_DEV_DIR:-/dev}
MTDERASE=${MTDERASE:-mtderase}

die() { echo "fw-update: $*" >&2; exit 1; }

YES=
if [ "${1:-}" = -y ]; then YES=1; shift; fi
FILE=${1:-}
WANT=${2:-}
[ -n "$FILE" ] || { echo "usage: fw-update [-y] FILE [MD5]" >&2; exit 2; }
[ -r "$FILE" ] || die "can not read $FILE"

# The partition named "firmware", not a fixed number.
DEV=
for d in "$MTD_SYSFS"/mtd*; do
	[ -r "$d/name" ] || continue
	if [ "$(cat "$d/name")" = firmware ]; then
		DEV=$MTD_DEV_DIR/${d##*/}
		PART_SIZE=$(cat "$d/size")
		break
	fi
done
[ -n "$DEV" ] || die 'no MTD partition named "firmware"'

LEN=$(wc -c < "$FILE")
LEN=$((LEN + 0))
[ "$LEN" -gt 64 ] || die "$FILE is too small ($LEN bytes)"
[ "$LEN" -le "$PART_SIZE" ] || die "$FILE ($LEN bytes) does not fit $DEV ($PART_SIZE bytes)"
MAGIC=$(dd if="$FILE" bs=4 count=1 2>/dev/null | hexdump -C | head -n 1 | cut -c11-21)
[ "$MAGIC" = "a0 00 00 03" ] || die "$FILE is not a firmware image (magic '$MAGIC', want 'a0 00 00 03')"

SUM=$(md5sum < "$FILE" | cut -d' ' -f1)
if [ -n "$WANT" ] && [ "$SUM" != "$WANT" ]; then
	die "md5 of $FILE is $SUM, expected $WANT (damaged copy?); nothing written"
fi

echo "fw-update: $FILE, $LEN bytes, md5 $SUM"
echo "fw-update: target $DEV ($PART_SIZE bytes, partition \"firmware\")"
if [ -z "$YES" ]; then
	# BusyBox 1.6.1 here has no printf: plain echo, answer on the next line.
	echo "Erase $DEV and write the image? Type yes and press Enter:"
	read ans
	[ "$ans" = yes ] || die "cancelled, nothing written"
fi

write_once() {
	$MTDERASE "$DEV" || return 1
	dd if="$FILE" of="$DEV" bs=64k 2>/dev/null || return 1
	GOT=$(dd if="$DEV" bs="$LEN" count=1 2>/dev/null | md5sum | cut -d' ' -f1)
	[ "$GOT" = "$SUM" ]
}

echo "fw-update: erasing and writing (do not power off)..."
if ! write_once; then
	echo "fw-update: verify failed (read back ${GOT:-nothing}), retrying once..."
	if ! write_once; then
		echo "fw-update: FAILED, read back ${GOT:-nothing}, want $SUM" >&2
		echo "fw-update: DO NOT POWER OFF. Run fw-update again, or write the stock image." >&2
		exit 1
	fi
fi
sync
echo "fw-update: OK, $DEV holds $FILE (md5 $SUM). Reboot by power cycle."
