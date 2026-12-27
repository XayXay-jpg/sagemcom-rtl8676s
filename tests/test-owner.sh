#!/bin/sh
# Run in a disposable Linux directory with qemu-user and OpenSSH installed.
set -eu
bb=$(realpath "$1")
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sed -n '/^# A keyless image/,$p' linux/rootfs/net-up.sh |
    sed 's|/data/|./|g;s|/root/.ssh/|./|g;s|/usr/sbin/dropbear|./dropbear|g;s|/etc/dropbear|./state|g' > "$tmp/check"
cd "$tmp"
for name in awk cp mv chmod mkdir; do
    printf '#!/bin/sh\nexec qemu-mips "%s" %s "$@"\n' "$bb" "$name" > "$name"
    chmod +x "$name"
done
printf '#!/bin/sh\n[ "$*" = "-R -s" ] && touch started\n' > dropbear
chmod +x dropbear
run() {
    PATH="$tmp:$PATH" qemu-mips "$bb" ash check
}
run
test ! -e started
echo 'invalid' > fw7-owner.pub
run
test ! -e started
ssh-keygen -q -t ed25519 -N '' -f test
awk '{print $1, $2}' test.pub > valid
cat valid valid > fw7-owner.pub
run
test ! -e started
cp valid fw7-owner.pub
run
test -e started
cmp valid authorized_keys
test "$(stat -c %a authorized_keys)" = 600
rm started
echo invalid > fw7-owner.pub
run
cmp valid authorized_keys
test -e started
echo "PASS: missing, invalid, multiple, valid and existing owner keys"
