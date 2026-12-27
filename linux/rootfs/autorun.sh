#!/bin/sh
# User script: runs once at boot from /init, before the console shell.
echo '=== autorun.sh: own firmware is running ==='
uname -a
free
echo "uptime: $(cat /proc/uptime)"
/usr/bin/hello
# Persistent storage: mount /data (JFFS2) before the network (SSH host keys).
if [ -x /etc/data-up.sh ]; then
	/etc/data-up.sh
fi
if [ -d /sys/class/net/eth0 ]; then
	echo 'Ethernet: starting DHCP and SSH in the background'
	/etc/net-up.sh boot > /tmp/net-up.log 2>&1 &
fi
# The user's own boot script on /data: edit it on the router, no rebuild.
# Runs in the background so a mistake in it can not block the console
# or SSH. Output: /tmp/autostart.log.
if [ -f /data/autostart.sh ]; then
	echo 'autorun: starting /data/autostart.sh (log: /tmp/autostart.log)'
	sh /data/autostart.sh > /tmp/autostart.log 2>&1 &
fi
echo '=== autorun.sh done ==='
