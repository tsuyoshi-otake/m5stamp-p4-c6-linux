#!/bin/sh
# Both network profiles must preserve the module loader's exit code and
# avoid a success marker after an insertion or clock-validation failure.
set -eu
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
# Run the actual M3 executable with a fake module tree. The loader validates
# arguments and the log level *at the moment of insmod* (#25 and #26).
target=network
here=$(cd "$(dirname "$0")" && pwd)
sh "$here/network-host.sh" "$d" network
sh "$here/network-host.sh" "$d" minimal
cd "$d"
mkdir -p etc/board proc/sys/kernel run boot tmp sbin usr/bin \
	sys/module/esp32_sdio/parameters lib/modules/test/updates lib/modules/test/extra
printf 'test\n' > proc/sys/kernel/osrelease
: > proc/modules
printf '/sbin/modprobe\n' > proc/sys/kernel/modprobe
printf 'board\n' > etc/hostname
: > tmp/config.txt
printf '5\n' > etc/board/sdio-clock-mhz
printf '5\n' > sys/module/esp32_sdio/parameters/clockspeed
: > lib/modules/test/updates/esp32_sdio.ko
cat > sbin/insmod <<'EOF_STUB'
#!/bin/sh
set -eu
[ -z "$expected_level" ] || [ "$(cat run/test-loglevel)" = "$expected_level" ] || exit 90
[ "$1" = "$PWD/lib/modules/test/$location/esp32_sdio.ko" ] || exit 91
[ "$2" = "clockspeed=$mhz" ] || exit 92
printf '%s\n' "$2" >> loads
exit "$status"
EOF_STUB
cat > usr/bin/sha256sum <<'EOF_STUB'
#!/bin/sh
printf '%064d  %s\n' 1 "$1"
EOF_STUB
chmod +x sbin/insmod usr/bin/sha256sum
export mhz=5 expected_level=4 location=updates status=0
unset ES_SDIO_MHZ
start() {
	rc=0
	"./$target" start > init.log 2>&1 || rc=$?
	if [ "$rc" != "$1" ]; then
		cat init.log >&2
		echo "expected S40 exit $1, got $rc" >&2
		exit 1
	fi
	[ ! -d run/.netapply.lock ]
}
for status in 1 17 127; do
	start "$status"
	grep -Fxq "ES_SDIO_INSMOD_FAIL rc=$status ko=$PWD/lib/modules/test/$location/esp32_sdio.ko requested_mhz=$mhz" init.log
done
status=0
start 0
grep -Fq 'ES_SDIO_LOAD_OK source=S40 requested_mhz=5 module_param_mhz=5' init.log
[ -z "$(cat proc/sys/kernel/modprobe)" ]
[ "$(cat run/test-hostname)" = board ]
# A value mismatch must not be reported as successful module insertion.
printf '10\n' > sys/module/esp32_sdio/parameters/clockspeed
start 70
grep -Fq 'ES_SDIO_CLOCK_FAIL' init.log
! grep -Fq 'ES_SDIO_LOAD_OK' init.log || exit 1
mv lib/modules/test/updates/esp32_sdio.ko lib/modules/test/extra/
location=extra expected_level=8 mhz=10
printf '\357\273\277  debug = 1 \r\nsdio_mhz=10\r\nhostname=lab\r\n' > tmp/config.txt
start 0
[ "$(cat run/test-hostname)" = lab ]
grep -Fq 'ES_SDIO_LOAD_OK source=S40 requested_mhz=10 module_param_mhz=10' init.log
[ "$(wc -l < loads)" -eq 6 ]
printf 'esp32_sdio 1024 0 - Live 0x00000000\n' > proc/modules
start 0
grep -Fq 'ES_SDIO_PRELOADED=1' init.log
[ "$(wc -l < loads)" -eq 6 ]
ES_SDIO_MHZ=9; export ES_SDIO_MHZ
start 70
grep -Fq 'ES_SDIO_CLOCK_FAIL' init.log
unset ES_SDIO_MHZ

# Check the CLI switch, not just source strings. Boot-only settings do not
# take the radio down. A station does not need a restart for an AP prefix.
: > init.log
# m5-config waits for a completed apply. Starting the service never moves
# this counter, and a corrupt value starts a fresh sequence at 1.
[ ! -e run/.netapply.done ]
count=0
for key in ssh_password_auth sdio_mhz watchdog lp_core lp_program lp_period deepsleep; do
	./network apply "$key" >> init.log
	grep -Fq "$key= changed" init.log
	count=$((count + 1))
	[ "$(cat run/.netapply.done)" = "$count" ]
	[ ! -d run/.netapply.lock ]
done
echo garbage > run/.netapply.done
./network apply maxcpus >> init.log
[ "$(cat run/.netapply.done)" = 1 ]
grep -Fq 'maxcpus= has no effect' init.log
./network apply wifi_ap_prefix >> init.log
if grep -q 'ES_SDIO_' init.log; then exit 1; fi
# The boot hostname returns when a live edit deletes hostname=.
: > tmp/config.txt
./network apply hostname
[ "$(cat run/test-hostname)" = board ]
# Credential changes attempt HUP before falling back to a full reload.
# There is no running supplicant in this isolated root.
for key in wifi_ssid wifi_psk wifi_pmf ssid wpa_supplicant.conf; do
	./network apply "$key" > init.log
	grep -Fq 'Wi-Fi reload without a restart failed' init.log
	grep -Fq 'ES_SDIO_PRELOADED=1' init.log
done
./network apply unknown-key > init.log
grep -Fq 'has no targeted apply' init.log
grep -Fq 'ES_SDIO_PRELOADED=1' init.log
printf 'network={\n  mode=2\n}\n' > boot/wpa_supplicant.conf
./network apply wifi_ap_prefix > init.log
grep -Fq 'ES_SDIO_PRELOADED=1' init.log
echo 'PASS: native S40 module loading, console level, live settings and exit codes'

# The M2/M3 image accepts a narrower clock list and refuses preloaded
# drivers. Verify the asynchronous handoff separately from DHCP polling.
target=minimal
expected_level=
start 70
grep -Fq 'ES_SDIO_PRELOADED=1' init.log
: > proc/modules
export ES_SDIO_MHZ=20
start 70
grep -Fq 'ES_SDIO_CLOCK_FAIL' init.log
unset ES_SDIO_MHZ
mhz=5
printf '5\n' > sys/module/esp32_sdio/parameters/clockspeed
for status in 1 17 127; do
	start "$status"
	grep -Fxq "ES_SDIO_INSMOD_FAIL rc=$status ko=$PWD/lib/modules/test/$location/esp32_sdio.ko requested_mhz=$mhz" init.log
done
status=0
mkdir -p etc/init.d sys/class/net/wlan0
cat > etc/init.d/S40network <<'EOF_HANDOFF'
#!/bin/sh
printf '%s\n' "$*" > started
EOF_HANDOFF
cat > sbin/udhcpc <<'EOF_DHCP'
#!/bin/sh
printf '%s\n' "$*" >> leases
EOF_DHCP
chmod +x etc/init.d/S40network sbin/udhcpc
start 0
grep -Fq 'ES_SDIO_LOAD_OK' init.log
i=0
until grep -Fxq -- '--wait-wlan' started 2>/dev/null; do
	i=$((i+1))
	[ "$i" -lt 100 ] || exit 1
	sleep .01
done
./minimal --wait-wlan > init.log
grep -Fq 'wlan0 did not appear' init.log
[ ! -e leases ]
echo 2 > sys/class/net/wlan0/ifindex
./minimal --wait-wlan > init.log
grep -Fq 'without an IPv4 address' init.log
grep -Fxq -- '-i wlan0 -q -n -t 5 -T 3 -A 5' leases
: > run/test-ip
./minimal --wait-wlan > init.log
[ ! -s init.log ] && [ "$(wc -l < leases)" -eq 2 ] || exit 1
./minimal stop
echo 'PASS: minimal network loader, background handoff and DHCP'
