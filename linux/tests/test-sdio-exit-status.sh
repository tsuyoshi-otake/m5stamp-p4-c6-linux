#!/bin/sh
# Exercise only the module load block with a stub. On BusyBox hush the
# first command in an else branch can see $? = 0 after a failed condition.
set -e
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
for file in linux/m3-lab/rootfs-overlay/etc/init.d/S40network \
	linux/buildroot-external/board/stamp-p4/rootfs-overlay/etc/init.d/S40network; do
	cat > "$d/probe" <<'EOF'
KO=/fixture/driver.ko
WANT_MHZ=5
insmod() {
	[ "$1" = "$KO" ] && [ "$2" = "clockspeed=5" ] || exit 92
	return "$status"
}
status=$1
EOF
	sed -n '/^[[:blank:]]*insmod "\$KO" /,/^[[:blank:]]*MODULE_SOURCE=S40$/p' "$file" >> "$d/probe"
	echo 'test "$MODULE_SOURCE" = S40' >> "$d/probe"
	sh "$d/probe" 0
	for code in 1 17 127; do
		rc=0
		sh "$d/probe" "$code" 2>"$d/error" || rc=$?
		test "$rc" = "$code"
		grep -Fqx "ES_SDIO_INSMOD_FAIL rc=$code ko=/fixture/driver.ko requested_mhz=5" "$d/error"
	done
done
echo 'PASS: S40 propagates module load errors'
