#!/bin/sh
# Exercise the init scripts' actual predicates without starting services.
set -eu
overlay=$(cd "$(dirname "$0")/../m3-lab/rootfs-overlay" && pwd)
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
sed -n '/^password_auth_off()/,/^}/p; /^enabled()/,/^}/p' \
	"$overlay/etc/init.d/S85ssh" "$overlay/etc/init.d/S90watchdog" |
	sed 's|/tmp/config.txt|"$d/config"|
	     s|/home/m5/.ssh/authorized_keys|"$d/keys"|' > "$d/functions"
. "$d/functions"

check() {
	ssh=0 wdt=0
	if password_auth_off > "$d/log"; then ssh=1; fi
	if enabled; then wdt=1; fi
	if [ "$ssh/$wdt" != "$1" ]; then
		echo "FAIL: $2 (ssh key-only/watchdog $ssh/$wdt, expected $1)" >&2
		exit 1
	fi
}

# One sed per flag. An absent or unreadable file must leave both off.
(
	mkdir "$d/bin"
	ln -s "$(command -v sed)" "$d/bin/sed"
	PATH="$d/bin"
	check 0/0 missing
	printf 'watchdog=1\nssh_password_auth=no' > "$d/config"
	check 0/1 'no authorized keys'
	[ -s "$d/log" ]
	: > "$d/keys"
	check 0/1 'empty authorized keys'
	[ -s "$d/log" ]
	echo present > "$d/keys"
	check 1/1 'unterminated final line'
	printf '\tssh_password_auth \t=\t n  o  \r\n watchdog\t= \t1  \r\n' > "$d/config"
	check 1/1 'CRLF, tabs around keys and spaces inside values'
	printf 'ssh_password_auth=n\to\nwatchdog=1\t\r\n' > "$d/config"
	check 0/0 'internal and trailing tabs are significant'
	printf 'ssh_password_auth=\nssh_password_auth=no\nwatchdog=0\nwatchdog=1\n' > "$d/config"
	check 0/0 'first match including an empty value'
	printf 'ssh_password_auth=no\nssh_password_auth=yes\nwatchdog=1\nwatchdog=0\n' > "$d/config"
	check 1/1 'ignore a later override'
	printf '#ssh_password_auth=no\nwatchdog_x=1\nxwatchdog=1\nssh_password_auth=no #comment\nwatchdog=1=' > "$d/config"
	check 0/0 'only exact keys and values'
	printf 'ssh_password_auth=no\r\r\nwatchdog=1\r \n' > "$d/config"
	check 0/0 'only one final CR is stripped before removing spaces'
)
echo 'PASS: SSH and watchdog boot flags'
