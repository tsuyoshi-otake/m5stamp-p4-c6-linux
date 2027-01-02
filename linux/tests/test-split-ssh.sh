#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
mkdir -p "$t/target/usr/bin" "$t/target/etc"
for tool in dropbear dropbearkey dropbearconvert dbclient scp; do
	echo "$tool" >"$t/$tool"
	ln -s ../sbin/dropbear "$t/target/usr/bin/$tool"
done
cat >"$t/check.mk" <<'END'
INSTALL = install
DROPBEAR_MAKE = default
DROPBEAR_TARGET_BINS = dropbearkey dropbearconvert dbclient scp ssh
include buildroot-external/package/board-profiles/split-ssh.mk
$(out)/probe:
	@echo '$(DROPBEAR_MAKE)'
	$(DROPBEAR_INSTALL_TARGET_CMDS)
END
try_profile() {
	make -s -f "$t/check.mk" out="$t" TARGET_DIR="$t/target" BR2_PACKAGE_LAB_SERVICES="$1" P4_SPLIT_SSH="$2"
}
test "$(try_profile y 0)" = default
test "$(try_profile n 1)" = default
try_profile y 1 >"$t/result"
grep -q 'MULTI=0 SCPPROGRESS=1 PROGRAMS="dropbear dbclient dropbearconvert dropbearkey scp"' "$t/result"
cmp "$t/dropbear" "$t/target/usr/sbin/dropbear"
for tool in dropbearkey dropbearconvert dbclient scp; do
	test -x "$t/target/usr/bin/$tool"
	cmp "$t/$tool" "$t/target/usr/bin/$tool"
done
test "$(readlink "$t/target/usr/bin/ssh")" = dbclient
test "$(readlink "$t/target/etc/dropbear")" = /var/run/dropbear
echo "Dropbear standalone install PASS"
