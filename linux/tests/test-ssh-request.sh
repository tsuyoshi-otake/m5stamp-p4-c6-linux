#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Exercise S85ssh in a private tree with fake host keys and no real signals.
set -eu
overlay=$(cd "$(dirname "$0")/../m3-lab/rootfs-overlay" && pwd)
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
mkdir -p "$d/bin" "$d/run" "$d/home/m5/.ssh"
export d
cp "$overlay/etc/inetd.conf" "$d/base"
cat > "$d/bin/run-system" <<'SH'
#!/bin/sh
[ "$ES_SYSMARK" = 1 ] || exit 1
echo marked >> "$d/marked"
exec "$@"
SH
cat > "$d/bin/dropbearkey" <<'SH'
#!/bin/sh
[ "$1 $2 $3" = '-t ed25519 -f' ] || exit 1
echo keygen >> "$d/count"
# The guest's dropbearkey leaves an auxiliary file beside the private key.
echo auxiliary > "$4.pub"
case "${fixture:-}" in
	fail) exit 1 ;;
	empty) : > "$4" ;;
	slow) touch "$d/in-progress"; sleep 1; echo fixture > "$4" ;;
	*) echo fixture > "$4" ;;
esac
SH
printf '#!/bin/sh\necho "${uid:-0}"\n' > "$d/bin/id"
printf '#!/bin/sh\nexit 99\n' > "$d/bin/inetd"
chmod +x "$d/bin/"*
# Replace absolute host operations before executing any part of the script.
sed -e 's|/usr/bin/id|"$d"/bin/id|g; s|/usr/sbin/inetd|"$d"/bin/inetd|g' \
	-e 's|/usr/sbin/run-system|"$d"/bin/run-system|g; s|/etc/inetd.conf|"$d"/base|g' \
	-e 's|/run/|"$d"/run/|g; s|/tmp/config.txt|"$d"/config.txt|g' \
	-e 's|/home/m5/|"$d"/home/m5/|g; s|/proc/sys/vm/drop_caches|"$d"/cache|g' \
	-e 's|mount -o remount,|: remount,|; s|kill -HUP 1$|echo hup >> "$d"/signals|' \
	"$overlay/etc/init.d/S85ssh" > "$d/ssh"
if grep -Eq '^[[:space:]]*(kill|killall|mount|respawn) |/proc/|\.es-inetd-sup' "$d/ssh"; then
	echo 'unexpected host operation or legacy PID dependency' >&2
	exit 1
fi
chmod +x "$d/ssh"
PATH=$d/bin:$PATH
export PATH
unset ES_SYSMARK
request=$d/run/.es-inetd-request
stopped=$d/run/.es-inetd-stopped
key=$d/run/dropbear_ed25519_host_key
echo 1 > "$d/run/.es-inetd-sup"
echo 'ssh_password_auth=no' > "$d/config.txt"
if uid=1000 "$d/ssh" start; then exit 1; fi
chmod -x "$d/bin/inetd"
if "$d/ssh" start; then exit 1; fi
chmod +x "$d/bin/inetd"
for fixture in fail empty; do
	if fixture=$fixture "$d/ssh" start; then exit 1; fi
	test ! -e "$request" && test ! -e "$key" && test ! -e "$stopped" || exit 1
	test ! -e "$d/run/.es-ssh.lock"
done
test ! -e "$d/signals"

# Concurrent requests must create the key and publish exactly once.
: > "$d/count"
fixture=slow "$d/ssh" start &
pid=$!
i=0
while [ ! -e "$d/in-progress" ]; do
	i=$((i + 1))
	test "$i" -lt 100
	sleep 0.05
done
test ! -e "$request"
"$d/ssh" restart
wait "$pid"
test "$(wc -l < "$d/count")" -eq 1
test "$(wc -l < "$d/signals")" -eq 1
test ! -e "$d/run/.es-ssh.lock"
test "$(stat -c %a "$key")" = 600
test "$(stat -c %a "$request")" = 600
printf 'normal\n' | cmp - "$request"
"$d/ssh" stop
test ! -e "$request"
test -f "$stopped"
"$d/ssh" restart
"$d/ssh" reload
test ! -e "$request"
test "$(wc -l < "$d/signals")" -eq 2
echo fixture > "$d/home/m5/.ssh/authorized_keys"
# Reject a broken key-only configuration without publishing normal mode.
: > "$d/base"
if "$d/ssh" start; then exit 1; fi
test ! -e "$request"
test -f "$stopped"
test "$(wc -l < "$d/signals")" -eq 2
cp "$overlay/etc/inetd.conf" "$d/base"
"$d/ssh" start
printf 'keys\n' | cmp - "$request"
test ! -e "$stopped"
test "$(stat -c %a "$d/run/inetd.conf")" = 600
grep -q '^22 stream tcp nowait.20 root /usr/sbin/run-system run-system -u /usr/sbin/dropbear -s -i -g -r /run/dropbear_ed25519_host_key$' "$d/run/inetd.conf"
inode=$(stat -c %i "$request")
"$d/ssh" reload
"$d/ssh" start
test "$(stat -c %i "$request")" = "$inode"
test "$(wc -l < "$d/count")" -eq 1
test "$(wc -l < "$d/signals")" -eq 3
test -s "$d/marked"
echo 'PASS: S85ssh request modes, preparation failures, locking and intentional stop'
