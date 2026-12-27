#!/bin/sh
# Persistent /data: JFFS2 on the "data" MTD partition.
#
#   /etc/data-up.sh          (autorun.sh, every boot) mount /data if the
#                            partition already holds JFFS2; never writes flash
#                            otherwise
#   /etc/data-up.sh format   create /data once: erase the data partition and
#                            mount it (JFFS2 then writes its cleanmarkers)
#
# Mounting JFFS2 on an erased partition already writes flash (cleanmarkers),
# so that only happens on the explicit "format". A JFFS2 that fails to mount
# is reported and left alone: nothing is erased automatically.

DATADEV=
for d in /sys/class/mtd/mtd*; do
	[ -r "$d/name" ] || continue
	if [ "$(cat "$d/name")" = data ]; then
		DATADEV=/dev/${d##*/}
		break
	fi
done
if [ -z "$DATADEV" ]; then
	echo 'data-up: no "data" MTD partition (flash driver not loaded?)'
	exit 1
fi
BLK=/dev/mtdblock${DATADEV#/dev/mtd}
mkdir -p /data

if [ "$1" = format ]; then
	echo "data-up: erasing $DATADEV and creating JFFS2 on /data"
	umount /data 2>/dev/null
	mtderase "$DATADEV" || { echo 'data-up: erase failed'; exit 1; }
	mount -t jffs2 "$BLK" /data || { echo 'data-up: mount failed'; exit 1; }
else
	# Bytes other than 0xFF in the first 64: 0 = never formatted.
	used=$(dd if="$DATADEV" bs=64 count=1 2>/dev/null | tr -d '\377' | wc -c)
	if [ "$used" -eq 0 ]; then
		echo 'data-up: data partition is empty; run "/etc/data-up.sh format" once to create /data'
		exit 0
	fi
	if ! mount -t jffs2 "$BLK" /data; then
		echo "data-up: JFFS2 on $DATADEV does not mount; left untouched"
		echo 'data-up: "/etc/data-up.sh format" erases it and starts an empty /data'
		exit 1
	fi
fi
echo "data-up: /data mounted ($DATADEV, JFFS2)"

# SSH host keys survive reboots: dropbear -R keeps them in /etc/dropbear.
mkdir -p /data/dropbear /etc/dropbear
chmod 700 /data/dropbear
mount -o bind /data/dropbear /etc/dropbear || echo 'data-up: dropbear keys stay in RAM'
