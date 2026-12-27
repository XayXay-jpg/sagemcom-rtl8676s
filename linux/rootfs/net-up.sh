#!/bin/sh
# Bring up Ethernet: all switch ports (0-4) are one LAN (eth0).
# Usage: /etc/net-up.sh            DHCP now (gives up after 5 tries)
#        /etc/net-up.sh boot       DHCP client stays in background (autorun)
#        /etc/net-up.sh IP GW      static address and gateway
# MAC, first that works: /data/mac (one line, aa:bb:cc:dd:ee:ff), the factory
# LAN MAC from the HW config in Flash (hwconfig -m, the one on the sticker),
# otherwise stop to avoid duplicate hardware addresses.
MAC=
[ -r /data/mac ] && MAC=$(head -n 1 /data/mac)
[ -n "$MAC" ] || MAC=$(hwconfig -m 2>/dev/null)
[ -n "$MAC" ] || { echo "net-up: no hardware address"; exit 1; }

ifconfig lo 127.0.0.1 up
ifconfig eth0 down 2>/dev/null
if ! ifconfig eth0 hw ether "$MAC"; then
	echo 'net-up: MAC rejected'
	exit 1
fi
echo "net-up: MAC $MAC"
ifconfig eth0 up || exit 1
case "$1" in
boot)
	# Keeps running: retries until a cable/lease appears and renews it.
	udhcpc -i eth0 -b
	;;
'')
	udhcpc -i eth0 -n -q -t 5 || echo 'net-up: no DHCP answer (cable? port?)'
	;;
*)
	ifconfig eth0 "$1" netmask 255.255.255.0
	[ -n "$2" ] && route add default gw "$2" dev eth0
	;;
esac
ifconfig eth0

killall dropbear 2>/dev/null
# A keyless image accepts one locally provisioned public key on trusted JFFS2.
if [ ! -s /root/.ssh/authorized_keys ] && [ -f /data/fw7-owner.pub ]; then
    umask 077
    valid=no
    {
        if read -r kind key extra && [ "$kind" = ssh-ed25519 ] &&
           [ -z "$extra" ] && [ "${#key}" = 68 ] &&
           ! read -r rest && [ -z "$rest" ]; then
            case "$key" in
                *[!A-Za-z0-9+/]*) ;;
                AAAAC3NzaC1lZDI1NTE5AAAAI*) valid=yes ;;
            esac
        fi
    } < /data/fw7-owner.pub
    if [ "$valid" = yes ]; then
        echo "ssh-ed25519 $key" > /root/.ssh/owner.tmp &&
            chmod 600 /root/.ssh/owner.tmp &&
            mv /root/.ssh/owner.tmp /root/.ssh/authorized_keys
    fi
fi
# SSH: only keys from /root/.ssh/authorized_keys; host keys made on demand
# (-R) in RAM, so they change after every reboot until flash storage exists.
if [ -x /usr/sbin/dropbear ] && [ -s /root/.ssh/authorized_keys ]; then
	mkdir -p /etc/dropbear
	dropbear -R -s && echo 'net-up: dropbear SSH started (port 22, keys only)'
fi
