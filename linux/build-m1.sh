#!/usr/bin/env bash
set -euo pipefail

usage() {
	cat >&2 <<'EOF'
Usage: build-m1.sh <external-source-root|--vendor> <build-output> [--print-only] [--profile m1|m2|m3|m3-lab]

The source root is either the directory populated by tools/fetch-sources.sh or
the checked-in vendor submodules after `tools/fetch-sources.sh --vendor`.
Buildroot output and temporary patch staging remain outside the repository.
This script builds artifacts only; it never invokes esptool or writes flash.
C68-CLEAN-RELEASE is not this entry point: use build-c68.sh so boot-shim nm
addresses are rendered before 0038/0039 are staged.
Set TSENS_LINUX=1 to include the experimental ESP32-P4 LP-TSENS
driver, its REGI2C DAC readback gate, and the thermal sysfs endpoint.  This
requires the C68 profile and is separate from TSENS_ORACLE=1.
Set ESPHOSTED_DIAGNOSTICS=1 for full ESP-Hosted console breadcrumbs.
The default M3-lab image keeps those patches but applies 0024 so esp_info() in
esp_sdio.c stays at debug level and does not starve ARP/SSH on NOMMU.
Set SDIO_DEFAULT_MHZ to one of 1, 2, 5, or 10 to build a distinct
SDIO clock arm.  The value is compiled into esp32_sdio.ko and attested at boot.
The DTS caps the bus at 40 MHz; set SDIO_MAX_KHZ to 400, 1000, 2000,
5000, 10000 or 20000 to lower that cap in a test image (#21).
Set BOARD_WDT_TEST_TIMEOUT_S to 1..3600 for a bounded watchdog positive
control; the value is appended to the staged Linux bootargs only.
Set BOARD_WDT_TEST_NO_FEED=1 together with the timeout to disable the
watchdog feed in that test image; it is rejected for non-test builds.
Set BOARD_WDT_INJECT=0 to skip 0059. Default (BB builds) adds
`esp32p4_wdt.inject=1` (IRQ-on spin) and `=2` (local_irq_disable then spin).
Set LAB_TOOLS=0 with --profile m3-lab to leave out the bring-up
tools (tcpdump, MicroPython, dbclient, dropbearconvert, nc).  The default (1)
keeps the image that the hardware validation records describe.
Set LEGAL_INFO=1 to also run Buildroot's legal-info into
<vendor>/buildroot/legal-info (sources, patches and license texts, #31).  It
does not change any image.
--profile m3-lab reserves 64 KB of PSRAM for ramoops (kernel oops/panic and
console tail, #26); set PSTORE=0 to leave it out.  On hardware the console
record keeps the panic across both the panic=5 restart and a watchdog reset
of a hung kernel, together with a dmesg-ramoops record.
Set P4_PACKAGE_REUSE=1 only for repeated development builds with an unchanged
toolchain, source lock and dependencies. Reuses matching lab BusyBox,
wpa_supplicant and Dropbear packages. Leave unset for release builds.
Set BUILDROOT_JLEVEL=1 to serialize nested Buildroot package makes.
This is useful for BusyBox versions whose generated applet tables are not safe
when install-noclobber is invoked in parallel.
Set CMD53_BB_ALLOW_PIO=1 only for the explicit LINUX_ONLY=1
retention-BB PIO A/B; the normal retention-BB contract remains DMA-only.
Set STACKTRACE_DIAGNOSTICS=1 for the P4-only diagnostic image.  This
requires the retention-BB build and enables bounded WDT stack output,
KALLSYMS/DWARF data, and the CMD52 token-read boundary trace.
Set ESPHOSTED_CMD52_TRACE=0 with that diagnostic image to retain the
stacktrace/WDT build while omitting only the CMD52 UART observer.
Set ESPHOSTED_CMD52_MARKER=1 with CMD52_TRACE=0 to retain the
six-word CMD52 positive-control marker in the P4 retention area.  It writes
MARKER_MAGIC/ARMED before SDIO registration, then records TOKEN_ENTER,
AFTER_46, BEFORE_47, and AFTER_47 in separate words.
When the marker is enabled, the module also exposes the root-only
cmd52_marker_shot parameter; writing 1 to it clears the four stage words and
re-arms MAGIC/ARMED after normal Wi-Fi startup for one clean shot.

#5 SMP options:
The C68 profile (C68_CLEAN_RELEASE=1) boots both CPUs: the staged
DTS bootargs and CONFIG_CMDLINE are rewritten from maxcpus=1 to maxcpus=2
(same-length rewrite).  Set C68_MAXCPUS=1 to keep CPU1 parked.
Every build adds 0079, which drops the CLIC interrupt level with an mret at
IRQ entry (the fix for the interrupt latch); set C68_IRQ_LEVEL0=0
to leave it out.
Every build adds 0081, which clears MEXSTATUS.EXPT_VLD at exception entry
(the fix for the core lockup on a user fault after a context switch); set
C68_EXPT_CLEAR=0 to leave it out.
Diagnostics (C68 profile only, default OFF):
Set C68_MRET_TRACE=1 to add 0077: per-CPU trap/mret rings that
record the mcause each mret restores and a CPU0 watch (ES5_WATCH).
Set C68_DEAF_RESET=1 to add 0078: MWDT-restart the chip when
CPU1 stops taking interrupts (ES5_RESET).
EOF
}

if [[ $# -lt 2 || $# -gt 5 ]]; then
	usage
	exit 2
fi

source_arg=$1
output=$(mkdir -p -- "$2" && cd -- "$2" && pwd)
profile=m1
print_only=false
shift 2
while [[ $# -gt 0 ]]; do
	case "$1" in
		--print-only) print_only=true; shift ;;
		--profile)
			[[ $# -ge 2 ]] || { usage; exit 2; }
			profile=$2
			shift 2
			;;
		*) usage; exit 2 ;;
	esac
done
network_profile=false
ssh_profile=false
lab_profile=false
case "$profile" in
	m1) ;;
	m2) network_profile=true ;;
	m3) network_profile=true; ssh_profile=true ;;
	m3-lab) network_profile=true; ssh_profile=true; lab_profile=true ;;
	*) echo "unsupported profile: $profile" >&2; exit 2 ;;
esac

# Board selection (ES_BOARD): every Stamp hardware name in this script is
# driven by these four variables so the M-profile machinery stays shared.
# ES_BOARD=tab5 swaps in the Tab5 DTS/kernel-config/defconfig; the matching
# boot shim is built separately with linux/boot-shim/build.sh --profile tab5.
board="${ES_BOARD:-stamp-p4}"
case "$board" in
	stamp-p4)
		dts_base=esp32p4-m5stamp-p4
		kernel_config_src=linux.config
		br_defconfig=stamp_p4_defconfig
		intree_dts="espressif/stamp-p4"
		;;
	tab5)
		dts_base=esp32p4-tab5
		kernel_config_src=linux-tab5.config
		br_defconfig=tab5_defconfig
		intree_dts="espressif/tab5"
		;;
	*) echo "unsupported board: $board" >&2; exit 2 ;;
esac
board_dir="board/${board}"
# m3-lab is the release profile, so it defaults to the SDIO transport the
# shipped v0.2.1 image was validated with: IDMAC DMA with the noncoherent
# descriptor ring.  With the PIO default the C6 boot-up event arrives garbled
# ("read_packet: Drop invalid pkt") and wlan0 never appears.  An explicit
# value in the environment still wins.
if $lab_profile; then
	: "${SDIO_FORCE_PIO:=0}"
	: "${IDMAC_NONCOHERENT_RING:=1}"
fi
# Bring-up tools in m3-lab (#32).  Only lab-tools=0 enters the profile
# identity, so default builds keep their stamp and are not cleaned.
lab_tools=false
lab_tools_identity=""
case "${LAB_TOOLS:-1}" in
	1) if $lab_profile; then lab_tools=true; fi ;;
	0)
		$lab_profile || { echo "LAB_TOOLS=0 requires --profile m3-lab" >&2; exit 2; }
		lab_tools_identity=" lab-tools=0"
		;;
	*) echo "LAB_TOOLS must be 0 or 1" >&2; exit 2 ;;
esac
# ramoops in PSRAM (#26), on by default for m3-lab: it costs 64 KB of RAM.
pstore_identity=""
pstore_default=0
if $lab_profile; then pstore_default=1; fi
case "${PSTORE:-$pstore_default}" in
	0) ;;
	1)
		$lab_profile || { echo "PSTORE=1 requires --profile m3-lab" >&2; exit 2; }
		pstore_identity=" pstore=1"
		;;
	*) echo "PSTORE must be 0 or 1" >&2; exit 2 ;;
esac
sdio_default_mhz="${SDIO_DEFAULT_MHZ:-5}"
case "$sdio_default_mhz" in
	1|2|5|10) ;;
	*) echo "SDIO_DEFAULT_MHZ must be 1, 2, 5, or 10" >&2; exit 2 ;;
esac
# The DTS caps the SDIO bus at 40 MHz (max-frequency, #21).  This lowers the
# cap for a test image only; the default keeps the validated DTB.
sdio_max_identity=""
case "${SDIO_MAX_KHZ:-40000}" in
	40000) ;;
	400|1000|2000|5000|10000|20000)
		sdio_max_identity=" sdio-max-khz=${SDIO_MAX_KHZ}"
		;;
	*) echo "SDIO_MAX_KHZ must be 400, 1000, 2000, 5000, 10000, 20000 or 40000" >&2; exit 2 ;;
esac
wdt_test_timeout_s="${BOARD_WDT_TEST_TIMEOUT_S:-0}"
case "$wdt_test_timeout_s" in
	0) ;;
	''|*[!0-9]*) echo "BOARD_WDT_TEST_TIMEOUT_S must be 0 or an integer from 1 to 3600" >&2; exit 2 ;;
	*) (( wdt_test_timeout_s >= 1 && wdt_test_timeout_s <= 3600 )) || {
		echo "BOARD_WDT_TEST_TIMEOUT_S must be 0 or an integer from 1 to 3600" >&2
		exit 2
	} ;;
esac
wdt_test_no_feed="${BOARD_WDT_TEST_NO_FEED:-0}"
case "$wdt_test_no_feed" in
	0|1) ;;
	*) echo "BOARD_WDT_TEST_NO_FEED must be 0 or 1" >&2; exit 2 ;;
esac
if [[ "$wdt_test_no_feed" != "0" && "$wdt_test_timeout_s" == "0" ]]; then
	echo "BOARD_WDT_TEST_NO_FEED requires BOARD_WDT_TEST_TIMEOUT_S" >&2
	exit 2
fi
wdt_inject="${BOARD_WDT_INJECT:-1}"
case "$wdt_inject" in
	0|1) ;;
	*) echo "BOARD_WDT_INJECT must be 0 or 1" >&2; exit 2 ;;
esac
stacktrace_diagnostics="${STACKTRACE_DIAGNOSTICS:-0}"
case "$stacktrace_diagnostics" in
	0|1) ;;
	*) echo "STACKTRACE_DIAGNOSTICS must be 0 or 1" >&2; exit 2 ;;
esac
export STACKTRACE_DIAGNOSTICS="$stacktrace_diagnostics"
if [[ "$stacktrace_diagnostics" == "1" &&
      "${CMD53_RETENTION_BB:-0}" != "1" ]]; then
	echo "STACKTRACE_DIAGNOSTICS requires the retention-BB build" >&2
	exit 2
fi
cmd53_bb_allow_pio="${CMD53_BB_ALLOW_PIO:-0}"
case "$cmd53_bb_allow_pio" in
	0|1) ;;
	*) echo "CMD53_BB_ALLOW_PIO must be 0 or 1" >&2; exit 2 ;;
esac
if [[ "$cmd53_bb_allow_pio" == "1" &&
      ( "${LINUX_ONLY:-0}" != "1" ||
        "${CMD53_RETENTION_BB:-0}" != "1" ) ]]; then
	echo "CMD53_BB_ALLOW_PIO requires LINUX_ONLY=1 and retention BB" >&2
	exit 2
fi
if [[ "$stacktrace_diagnostics" == "1" && "$network_profile" != true ]]; then
	echo "STACKTRACE_DIAGNOSTICS requires a network profile" >&2
	exit 2
fi
cmd52_trace="${ESPHOSTED_CMD52_TRACE:-$stacktrace_diagnostics}"
case "$cmd52_trace" in
	0|1) ;;
	*) echo "ESPHOSTED_CMD52_TRACE must be 0 or 1" >&2; exit 2 ;;
esac
if [[ "$cmd52_trace" == "1" && "$stacktrace_diagnostics" != "1" ]]; then
	echo "ESPHOSTED_CMD52_TRACE requires stacktrace diagnostics" >&2
	exit 2
fi
export ESPHOSTED_CMD52_TRACE="$cmd52_trace"
cmd52_marker="${ESPHOSTED_CMD52_MARKER:-0}"
case "$cmd52_marker" in
	0|1) ;;
	*) echo "ESPHOSTED_CMD52_MARKER must be 0 or 1" >&2; exit 2 ;;
esac
if [[ "$cmd52_marker" == "1" &&
      "${CMD53_RETENTION_BB:-0}" != "1" ]]; then
	echo "ESPHOSTED_CMD52_MARKER requires the retention-BB build" >&2
	exit 2
fi
if [[ "$cmd52_marker" == "1" && "$stacktrace_diagnostics" != "1" ]]; then
	echo "ESPHOSTED_CMD52_MARKER requires stacktrace diagnostics" >&2
	exit 2
fi
if [[ "$cmd52_marker" == "1" && "$cmd52_trace" == "1" ]]; then
	echo "ESPHOSTED_CMD52_MARKER and CMD52_TRACE are mutually exclusive" >&2
	exit 2
fi
export ESPHOSTED_CMD52_MARKER="$cmd52_marker"
if [[ "$wdt_test_timeout_s" != "0" &&
      "${CMD53_RETENTION_BB:-0}" != "1" ]]; then
	echo "BOARD_WDT_TEST_TIMEOUT_S requires the retention-BB build" >&2
	exit 2
fi
if ! $network_profile && [[ "$sdio_default_mhz" != "5" ]]; then
	echo "SDIO_DEFAULT_MHZ is only valid for a network profile" >&2
	exit 2
fi

script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
firmware_root=$(cd -- "${script_dir}/.." && pwd)
ES_GIT_REV=$(git -C "$firmware_root" rev-parse --short=12 HEAD 2>/dev/null || echo unknown)
if [ -n "$(git -C "$firmware_root" status --porcelain --untracked-files=no 2>/dev/null)" ]; then ES_GIT_DIRTY=1; else ES_GIT_DIRTY=0; fi
ES_VERSION=$(git -C "$firmware_root" describe --tags --always 2>/dev/null || echo unknown)
: "${SOURCE_DATE_EPOCH:=$(git -C "$firmware_root" log -1 --format=%ct 2>/dev/null || date +%s)}"
export ES_GIT_REV ES_GIT_DIRTY ES_VERSION SOURCE_DATE_EPOCH
external_source_root="${script_dir}/buildroot-external"
lock_file="${firmware_root}/versions.lock.json"
if [[ "$source_arg" == "--vendor" ]]; then
	source_root="${firmware_root}/vendor"
	why_root="${source_root}/why2025-linux"
	linux_root="${source_root}/linux"
	buildroot_root="${source_root}/buildroot"
	hosted_root="${source_root}/esp-hosted/esp_hosted_ng/host"
else
	source_root=$(cd -- "$source_arg" && pwd)
	why_root="${source_root}/why2025_linux_reference"
	linux_root="${source_root}/linux_base"
	buildroot_root="${source_root}/buildroot"
	hosted_root="${source_root}/esp_hosted_ng/esp_hosted_ng/host"
fi
br_output="${output}/buildroot"
profile_stamp="${br_output}/.build-profile"
patch_stage="${output}/kernel-patches"
dts_stage="${output}/dts"
kernel_config_fragment="${output}/linux.config"
external_root="${output}/buildroot-external"
global_patch_stage="${output}/buildroot-global-patches"
m3_stage="${output}/m3-profile"
lab_stage="${output}/m3-lab-profile"
lab_provision_stage="${output}/m3-lab-provision"
c68_profile=false
if [[ "${C68_CLEAN_RELEASE:-0}" == "1" ]]; then
	c68_profile=true
fi
if [[ "${TSENS_LINUX:-0}" == "1" && "$c68_profile" != true ]]; then
	echo "TSENS_LINUX requires the C68 profile" >&2
	exit 2
fi
# #5: the C68 profile boots both CPUs unless C68_MAXCPUS=1; 0079
# and 0081 are on for every build unless C68_IRQ_LEVEL0=0 or
# C68_EXPT_CLEAR=0; the diagnostics stay opt-in.
if $c68_profile; then
	: "${C68_MAXCPUS:=2}"
fi
case "${C68_MAXCPUS:-1}" in
	1|2) ;;
	*) echo "C68_MAXCPUS must be 1 or 2" >&2; exit 2 ;;
esac
case "${C68_MRET_TRACE:-0}" in
	0|1) ;;
	*) echo "C68_MRET_TRACE must be 0 or 1" >&2; exit 2 ;;
esac
case "${C68_DEAF_RESET:-0}" in
	0|1) ;;
	*) echo "C68_DEAF_RESET must be 0 or 1" >&2; exit 2 ;;
esac
case "${C68_IRQ_LEVEL0:-1}" in
	0|1) ;;
	*) echo "C68_IRQ_LEVEL0 must be 0 or 1" >&2; exit 2 ;;
esac
case "${C68_EXPT_CLEAR:-1}" in
	0|1) ;;
	*) echo "C68_EXPT_CLEAR must be 0 or 1" >&2; exit 2 ;;
esac
if [[ "${C68_MAXCPUS:-1}" == "2" && "$c68_profile" != true ]]; then
	echo "C68_MAXCPUS=2 requires the C68 profile" >&2
	exit 2
fi
if [[ "${C68_MRET_TRACE:-0}" == "1" && "$c68_profile" != true ]]; then
	echo "C68_MRET_TRACE requires the C68 profile" >&2
	exit 2
fi
if [[ "${C68_DEAF_RESET:-0}" == "1" && "$c68_profile" != true ]]; then
	echo "C68_DEAF_RESET requires the C68 profile" >&2
	exit 2
fi
c68_stress_profile=false
c68_top_profile=false
if [[ "${C68_TOP:-0}" == "1" ||
      "${C68_L3_SMOKE:-0}" == "1" ||
      "${C68_STRESS:-0}" == "1" ]]; then
	c68_top_profile=true
fi
if [[ "${C68_STRESS:-0}" == "1" ]]; then
	c68_stress_profile=true
fi
if $c68_top_profile; then
	c68_profile_stage="${output}/c68-profile"
	rm -rf -- "$c68_profile_stage"
	mkdir -p -- "$c68_profile_stage"
	cp -- "${script_dir}/c68/busybox.fragment" \
		"${c68_profile_stage}/busybox.fragment"
fi

# Buildroot asks Git whether BR2_EXTERNAL is dirty while resolving the
# external tree.  Stage the small board definition outside the repository so
# this check is deterministic and does not walk the entire workspace (or its
# submodules) on every build.
rm -rf -- "$external_root"
mkdir -p -- "$external_root"
cp -a -- "${external_source_root}/." "$external_root/"
if $network_profile; then
	mkdir -p -- "${external_root}/${board_dir}/rootfs-overlay/etc/board"
	printf '%s\n' "$sdio_default_mhz" \
		>"${external_root}/${board_dir}/rootfs-overlay/etc/board/sdio-clock-mhz"
	python3 - "${external_root}/package/esp-hosted-ng/0002-stamp-p4-sdio-defaults.patch" "$sdio_default_mhz" <<'PY'
from pathlib import Path
import re
import sys

path = Path(sys.argv[1])
mhz = sys.argv[2]
text = path.read_text(encoding="utf-8")
pattern = re.compile(r"^\+static u32 clockspeed = [0-9]+;$", re.MULTILINE)
matches = pattern.findall(text)
if len(matches) != 1:
    raise SystemExit(
        f"SDIO_CLOCK_GATE_FAIL: expected one clockspeed patch line, found {len(matches)}"
    )
text = pattern.sub(f"+static u32 clockspeed = {mhz};", text, count=1)
path.write_text(text, encoding="utf-8", newline="\n")
PY
fi
if ! $network_profile; then
	# The shared board overlay and network-minimal provide the services for
	# M2/M3.  They are not harmless in M1: S40network starts a background
	# wlan0/DHCP wait loop even when the driver is absent, consuming process
	# slots and obscuring a bounded SMP test.  M1 also has no writable /var,
	# so seedrng's early write attempt is not useful there and can expose a
	# read-only-NOMMU startup fault.  Remove these inputs from the disposable
	# non-network profile.  Also remove them in post-build: an old shared
	# Buildroot target directory can retain files after its overlay input is
	# gone.
	# Tab5 shares the Stamp overlay via BR2_ROOTFS_OVERLAY, so the
	# network files must be removed from every board overlay that can
	# feed this image, not only the selected one.
	for rm_board in stamp-p4 tab5; do
		rm -f -- \
			"${external_root}/board/${rm_board}/rootfs-overlay/etc/init.d/S40network" \
			"${external_root}/board/${rm_board}/rootfs-overlay/etc/init.d/S41timesync" \
			"${external_root}/board/${rm_board}/rootfs-overlay/usr/sbin/sdio-diag"
	done
	cat >>"${external_root}/${board_dir}/post-build.sh" <<'EOF'

# Non-network profile boundary: do not let a reused Buildroot target retain
# network-only files from an earlier M2/M3 build.
rm -f -- \
	"${TARGET_DIR}/etc/init.d/S40network" \
	"${TARGET_DIR}/etc/init.d/S41timesync" \
	"${TARGET_DIR}/etc/init.d/S01seedrng" \
	"${TARGET_DIR}/usr/sbin/sdio-diag"
EOF
fi

if [[ ",${P4_KERNEL_LAB:-}," == *,rxguard,* ]]; then
	cp "$script_dir/experiments/0055-rxguard.patch" "$external_root/package/esp-hosted-ng/"
fi
if [[ ",${P4_KERNEL_LAB:-}," == *,rxpair,* ]]; then
	cp "$script_dir/experiments/0056-rxpair.patch" "$external_root/package/esp-hosted-ng/"
fi
if [[ ",${P4_KERNEL_LAB:-}," == *,pace,* ]]; then
	cp "$script_dir/experiments/0053-sdio-wait.patch" "$external_root/package/esp-hosted-ng/"
fi

case ",${P4_KERNEL_LAB:-}," in
	*,q200,*|*,q128,*|*,q96,*)
		case ",$P4_KERNEL_LAB," in
			*,q96,*) stop=96; resume=24 ;;
			*,q128,*) stop=128; resume=32 ;;
			*) stop=200; resume=40 ;;
		esac
		sed -e "s/^+#define TX_MAX_PENDING_COUNT    200$/+#define TX_MAX_PENDING_COUNT    $stop/" \
		    -e "s/^+#define TX_RESUME_THRESHOLD     40$/+#define TX_RESUME_THRESHOLD     $resume/" \
		    "$script_dir/experiments/0054-sdio-queue.patch" > "$external_root/package/esp-hosted-ng/0054-sdio-queue.patch" ;;
esac

# Experimental A/B control: omit only the bounded probe-time BOOT_POLL patch
# from the disposable BR2_EXTERNAL copy.  The checked-in series stays intact,
# so 0005's delayed manual esp_process_new_packet_intr() receive path and all
# later patches continue to apply unchanged.
if [[ "${ESPHOSTED_DISABLE_0010:-0}" == "1" ]]; then
	rm -- "${external_root}/package/esp-hosted-ng/0010-sdio-boot-packet-len-poll.patch"
fi
# Quiet default: keep the functional diagnostic patches (later patches in the
# series depend on their context) but demote console spam via 0024 (esp_info)
# and 0025 (remove BOOT_CMD53/RXTRACE console dumps; loglevel=8 still prints
# KERN_DEBUG) so formatting does not starve ARP/Dropbear on this NOMMU target.  Opt in to full console breadcrumbs with
# ESPHOSTED_DIAGNOSTICS=1 (drops 0024+0025 only).
if [[ "${ESPHOSTED_DIAGNOSTICS:-0}" == "1" ]]; then
	rm -f -- \
		"${external_root}/package/esp-hosted-ng/0024-quiet-sdio-diagnostics.patch" \
		"${external_root}/package/esp-hosted-ng/0025-quiet-sdio-hexdumps.patch"
fi
# Observe-only P4 host TX stage ledger (ES_TX … CMD53). Opt-in only: the
# markers use KERN_EMERG and sit on the SSH TX hot path, so keep them out of
# the default quiet acceptance image.
if [[ "${ESPHOSTED_TX_LEDGER:-0}" != "1" ]]; then
	rm -f -- \
		"${external_root}/package/esp-hosted-ng/0023-sdio-tx-stage-ledger.patch"
fi
# P4-only stacktrace/CMD52 boundary observer.  It is deliberately absent from
# every other image because KERN_EMERG per-byte markers are instrumentation,
# not acceptance-path behavior.  The CMD52 trace can also be omitted from a
# stacktrace image for a no-console-instrumentation control.
if [[ "$cmd52_trace" != "1" ]]; then
	rm -f -- \
		"${external_root}/package/esp-hosted-ng/0029-sdio-cmd52-boundaries.patch"
fi
if [[ "$cmd52_trace" != "1" &&
      -e "${external_root}/package/esp-hosted-ng/0029-sdio-cmd52-boundaries.patch" ]]; then
	echo "CMD52_TRACE_GATE_FAIL: observer patch was not removed" >&2
	exit 1
fi
# P4-only CMD52 positive-control marker.  The patch is rendered from the same
# boot-shim PA as 0052; never stage its BBDEAD template directly.  The optional
# shot-gate patch is staged only with the marker so a non-marker image cannot
# expose a control that has no retention contract.
rm -f -- \
	"${external_root}/package/esp-hosted-ng/0030-sdio-cmd52-retention-marker.patch" \
	"${external_root}/package/esp-hosted-ng/0031-sdio-cmd52-shot-gate.patch"
if [[ "$cmd52_marker" == "1" ]]; then
	marker_patch="${CMD53_BB_ESPHOSTED_MARKER_PATCH:-}"
	if [[ -z "$marker_patch" && -n "${KERNEL_PATCH_OVERRIDE_DIR:-}" ]]; then
		marker_patch="${KERNEL_PATCH_OVERRIDE_DIR}/0030-sdio-cmd52-retention-marker.patch"
	fi
	[[ -n "$marker_patch" && -f "$marker_patch" ]] || {
		echo "CMD52_MARKER_GATE_FAIL: missing rendered esp-hosted marker patch" >&2
		exit 1
	}
	if grep -q BBDEAD "$marker_patch"; then
		echo "CMD52_MARKER_GATE_FAIL: placeholder remains in marker patch" >&2
		exit 1
	fi
	cp -- "$marker_patch" \
		"${external_root}/package/esp-hosted-ng/0030-sdio-cmd52-retention-marker.patch"
	shot_gate_patch="${KERNEL_PATCH_OVERRIDE_DIR:-}/0031-sdio-cmd52-shot-gate.patch"
	if [[ ! -f "$shot_gate_patch" ]]; then
		shot_gate_patch="${external_source_root}/package/esp-hosted-ng/0031-sdio-cmd52-shot-gate.patch"
	fi
	[[ -f "$shot_gate_patch" ]] || {
		echo "CMD52_MARKER_GATE_FAIL: missing rendered shot-gate patch" >&2
		exit 1
	}
	cp -- "$shot_gate_patch" \
		"${external_root}/package/esp-hosted-ng/0031-sdio-cmd52-shot-gate.patch"
fi
# The CMD52 instrumentation builds require four byte accesses and the
# original token read path, including the per-byte retention markers.
if [[ "$cmd52_trace" == "1" || "$cmd52_marker" == "1" ]]; then
	rm -f -- "${external_root}/package/esp-hosted-ng/0051-sdio-trim-cmd52.patch" \
		"${external_root}/package/esp-hosted-ng/0052-sdio-bulk-duplex.patch"
fi
# Experiment 0053 BB6: install nm-rendered esp-hosted crumb only for retention BB.
rm -f -- "${external_root}/package/esp-hosted-ng/0026-cmd53-retention-bb6.patch"
if [[ "${CMD53_RETENTION_BB:-0}" == "1" ]]; then
	esp_bb6="${CMD53_BB_ESPHOSTED_PATCH:-}"
	if [[ -z "$esp_bb6" && -n "${KERNEL_PATCH_OVERRIDE_DIR:-}" ]]; then
		esp_bb6="${KERNEL_PATCH_OVERRIDE_DIR}/0026-cmd53-retention-bb6.patch"
	fi
	[[ -n "$esp_bb6" && -f "$esp_bb6" ]] || {
		echo "CMD53_BB_GATE_FAIL: missing rendered esp-hosted BB6 patch" >&2
		exit 1
	}
	if grep -q BBDEAD "$esp_bb6"; then
		echo "CMD53_BB_GATE_FAIL: placeholder remains in esp-hosted BB6 patch" >&2
		exit 1
	fi
	cp -- "$esp_bb6" "${external_root}/package/esp-hosted-ng/0026-cmd53-retention-bb6.patch"
fi

buildroot_for_make="$buildroot_root"
if $network_profile; then
	# M2 needs one Buildroot-tree patch to make wpa_supplicant selectable on
	# NOMMU.  Keep the locked submodule pristine: archive its exact commit into
	# the external output directory and patch that disposable copy.
	buildroot_for_make="${output}/buildroot-source"
	rm -rf -- "$buildroot_for_make"
	mkdir -p -- "$buildroot_for_make"
	git -C "$buildroot_root" archive --format=tar HEAD | tar -x -C "$buildroot_for_make"
	patch -p1 -d "$buildroot_for_make" \
		<"${script_dir}/m2/buildroot-patches/package-wpa-nommu.patch"
	# Linux 6.18's LICENSES/preferred/GPL-2.0 differs from the copy Buildroot
	# 2025.02 hashes (COPYING and the syscall note match); without the new
	# hash, legal-info (LEGAL_INFO=1) stops at linux-headers, whose
	# hash file is a symlink to linux/linux.hash.
	patch -p1 -d "$buildroot_for_make" \
		<"${script_dir}/m2/buildroot-patches/linux-6.18-license-hash.patch"
	rm -rf -- "$global_patch_stage"
	mkdir -p -- "${global_patch_stage}/wpa_supplicant"
	cp -- "${script_dir}/m2/buildroot-patches/wpa-os-unix-vfork.patch" \
		"${global_patch_stage}/wpa_supplicant/0001-os-unix-vfork-for-nommu.patch"
	# hush "set -e" fixes (#41): /bin/sh of every network image.
	mkdir -p -- "${global_patch_stage}/busybox"
	cp -- "${script_dir}/m2/busybox-patches/"*.patch \
		"${global_patch_stage}/busybox/"
	# uClibc-ng time64 struct rusage fix (Stamp-P4 #85): wait4() and
	# getrusage() returned shifted fields on riscv32.  The C library is
	# part of the Buildroot toolchain, so this rebuilds the toolchain.
	mkdir -p -- "${global_patch_stage}/uclibc"
	cp -- "${script_dir}/m2/uclibc-patches/"*.patch \
		"${global_patch_stage}/uclibc/"
	# Dropbear fixes for every SSH image (m3, m3-lab).  Numbered after the
	# m3-lab ledger series so both stack in one directory.
	if $ssh_profile; then
		mkdir -p -- "${global_patch_stage}/dropbear"
		cp -- "${script_dir}/m3/dropbear-patches/"*.patch \
			"${global_patch_stage}/dropbear/"
	fi
	# M3-lab only: Dropbear SSH stage ledger (kmsg/ttyGS1 markers) and pacing patch.
	if $lab_profile; then
		mkdir -p -- "${global_patch_stage}/dropbear"
		if [[ "${SSH_LEDGER:-0}" == "1" ]]; then
			cp -- "${script_dir}/m3-lab/dropbear-patches/"*.patch \
				"${global_patch_stage}/dropbear/"
		else
			if [[ -f "${script_dir}/m3-lab/dropbear-patches/0005-ssh-close-pacing.patch" ]]; then
				cp -- "${script_dir}/m3-lab/dropbear-patches/0005-ssh-close-pacing.patch" \
					"${global_patch_stage}/dropbear/"
			fi
		fi
		# BusyBox post-exec markers are surgical injects (see
		# m3-lab/busybox-patches/README.md), not part of the busybox/ patch
		# series staged above.
	fi
fi

if $ssh_profile; then
	# Stage the selected SSH profile outside BR2_EXTERNAL.  The repository is
	# often on a Windows filesystem, while Buildroot runs in a Linux container;
	# absolute generated paths avoid a second checkout and keep the source tree
	# read-only during the build.
	rm -rf -- "$m3_stage" "$lab_stage" "$lab_provision_stage"
	cp -a -- "${script_dir}/m3/." "$m3_stage/"
	if $lab_profile; then
		cp -a -- "${script_dir}/m3-lab/." "$lab_stage/"
		mkdir -p -- "${lab_provision_stage}/etc/board"
		python3 - "${lab_provision_stage}/etc/board/wpa_supplicant.conf" <<'PY'
import json
import os
import sys
from pathlib import Path

path = Path(sys.argv[1])
mode = os.environ.get("WIFI_MODE", "ap")
ssid = os.environ.get("WIFI_SSID", "m5")
psk = os.environ.get("WIFI_PSK", "m5stamp-p4-c6")

if mode == "ap":
    conf = (
        "update_config=0\n"
        "ap_scan=1\n\n"
        "# Issue #4 experiment for Android joins (not for v0.1.0): uncomment\n"
        "# to retry a phone against a plainer AP.  country= adds a Country IE\n"
        "# to beacons and pushes the regdom to the C6.  The pairwise=/group=\n"
        "# lines at the end of network={} come after CCMP and win, forcing\n"
        "# WPA2-TKIP, which also drops 802.11n and bisects the C6 CCMP/HT path.\n"
        "#country=JP\n\n"
        "network={\n"
        f"\tssid={json.dumps(ssid, ensure_ascii=False)}\n"
        "\tmode=2\n"
        "\tfrequency=2437\n"
        "\tkey_mgmt=WPA-PSK\n"
        "\tproto=RSN\n"
        "\tpairwise=CCMP\n"
        "\tgroup=CCMP\n"
        f"\tpsk={json.dumps(psk, ensure_ascii=False)}\n"
        "\t# issue #4 experiment: see the comment above network={}.\n"
        "\t#pairwise=TKIP\n"
        "\t#group=TKIP\n"
        "}\n"
    )
else:
    conf = (
        "update_config=0\n"
        "country=JP\n"
        "network={\n"
        f"\tssid={json.dumps(ssid, ensure_ascii=False)}\n"
        f"\tpsk={json.dumps(psk, ensure_ascii=False)}\n"
        "}\n"
    )
path.write_text(conf, encoding="utf-8")
path.chmod(0o600)
PY
	fi
fi

for command in git python3 make patch tar file cpio rsync bc; do
	command -v "$command" >/dev/null || { echo "missing host command: $command" >&2; exit 1; }
done
# A submodule uses a .git file while an external checkout commonly uses a
# .git directory; accept both forms and let the commit check below verify it.
[[ -e "$why_root/.git" && -e "$linux_root/.git" && -d "$buildroot_root" ]] || {
	echo "source root is incomplete; run tools/fetch-sources.sh first" >&2
	exit 1
}
if $network_profile && [[ ! -f "${hosted_root}/Makefile" ]]; then
	echo "M2 source root is missing ESP-Hosted-NG host/Makefile: ${hosted_root}" >&2
	exit 1
fi

python3 "${firmware_root}/tools/verify-source-lock.py"

locked_commit() {
	local key=$1
	python3 - "$lock_file" "$key" <<'PY'
import json, sys
lock, key = sys.argv[1:]
data = json.load(open(lock, encoding="utf-8"))
print(data["sources"][key]["commit"])
PY
}

assert_commit() {
	local key=$1 path=$2
	local expected actual
	expected=$(locked_commit "$key")
	actual=$(git -C "$path" rev-parse HEAD)
	[[ "$actual" == "$expected" ]] || {
		echo "$path is at $actual, expected locked $expected" >&2
		exit 1
	}
}

assert_commit why2025_linux_reference "$why_root"
assert_commit linux_base "$linux_root"
assert_commit buildroot "$buildroot_root"
linux_commit=$(locked_commit linux_base)
linux_tarball="${output}/linux-${linux_commit}.tar.gz"

# The stage is generated output. Recreate it so a retry cannot retain a
# reference patch from an earlier board-port attempt (notably the WHY2025 DTS
# hunk that Stamp-P4 must never apply).
rm -rf -- "$patch_stage"
mkdir -p -- "$patch_stage"
if $c68_profile; then
	[[ -n "${KERNEL_PATCH_OVERRIDE_DIR:-}" ]] || {
		echo "C68_GATE_FAIL: use linux/build-c68.sh (nm-rendered 0038/0039 required)" >&2
		exit 1
	}
	override_dir=$(cd -- "${KERNEL_PATCH_OVERRIDE_DIR}" && pwd)
	patch_stage_abs=$(cd -- "$patch_stage" && pwd)
	[[ "$override_dir" != "$patch_stage_abs" ]] || {
		echo "C68_GATE_FAIL: rendered patches must not live in kernel-patches stage" >&2
		exit 1
	}
	for c68_patch in \
		0038-c68-clean-release-spinwait.patch \
		0039-c68-clean-release-smpboot.patch; do
		[[ -f "${override_dir}/${c68_patch}" ]] || {
			echo "C68_GATE_FAIL: missing rendered ${c68_patch}" >&2
			exit 1
		}
		if grep -q C68DEAD "${override_dir}/${c68_patch}"; then
			echo "C68_GATE_FAIL: placeholder remains in ${c68_patch}" >&2
			exit 1
		fi
	done
fi
if [[ "${CMD53_RETENTION_BB:-0}" == "1" ]]; then
	# The canonical 0054 context is generated from the real 0019 + 0035
	# source. Do not silently try to apply it to a profile that omits 0035.
	[[ "$profile" == "m3-lab" ]] || {
		echo "CMD53_BB_GATE_FAIL: retention BB 0054 requires --profile m3-lab (0019 + 0035)" >&2
		exit 1
	}
	[[ -n "${KERNEL_PATCH_OVERRIDE_DIR:-}" ]] || {
		echo "CMD53_BB_GATE_FAIL: use linux/build-cmd53-bb.sh (nm-rendered 0052 required)" >&2
		exit 1
	}
	override_dir=$(cd -- "${KERNEL_PATCH_OVERRIDE_DIR}" && pwd)
	[[ -f "${override_dir}/0052-dw-mmc-cmd53-retention-bb.patch" ]] || {
		echo "CMD53_BB_GATE_FAIL: missing rendered 0052" >&2
		exit 1
	}
	[[ -f "${override_dir}/0053-mmc-cmd53-post-bb.patch" ]] || {
		echo "CMD53_BB_GATE_FAIL: missing rendered 0053" >&2
		exit 1
	}
	if grep -q BBDEAD "${override_dir}/0052-dw-mmc-cmd53-retention-bb.patch"; then
		echo "CMD53_BB_GATE_FAIL: placeholder remains in rendered 0052" >&2
		exit 1
	fi
	if grep -q BBDEAD "${override_dir}/0053-mmc-cmd53-post-bb.patch"; then
		echo "CMD53_BB_GATE_FAIL: placeholder remains in rendered 0053" >&2
		exit 1
	fi
	# The normal Shot C contract must observe DMA, not ambient FORCE_PIO=1.
	# The only permitted exception is the explicit volume-native Linux-only PIO
	# A/B; reject any other bypass that would still apply 0008 / ledgers.
	if [[ "${SDIO_FORCE_PIO:-1}" != "0" ]]; then
		if [[ "$cmd53_bb_allow_pio" == "1" &&
		      "${LINUX_ONLY:-0}" == "1" ]]; then
			echo "CMD53_BB_AB: allowing FORCE_PIO=1 only for explicit Linux-only retention-BB A/B" >&2
		else
			echo "CMD53_BB_GATE_FAIL: SDIO_FORCE_PIO must be 0 for retention BB (DMA)" >&2
			exit 1
		fi
	fi
	if [[ "${IDMAC_DESC_INVALIDATE:-0}" != "0" ||
	      "${CMD53_RX_DESC_BYTES:-0}" != "0" ]]; then
		echo "CMD53_BB_GATE_FAIL: IDMAC invalidate / CMD53_RX_DESC A/B patches must be 0 for retention BB" >&2
		exit 1
	fi
	if [[ "${IDMAC_NONCOHERENT_RING:-0}" != "0" ]]; then
		# Observed 2026-08-21: NC=0 (cached/manual sync) fails M3-lab Wi-Fi
		# association (SIOCSIFFLAGS), so SSH /bin/true is unreachable. Allow
		# NC=1 only with an explicit override; still not FORCE_PIO.
		if [[ "${CMD53_BB_ALLOW_IDMAC_NC:-0}" == "1" ]]; then
			echo "CMD53_BB_WARN: IDMAC_NONCOHERENT_RING=1 with ALLOW_IDMAC_NC (Wi-Fi reachability override)" >&2
		else
			echo "CMD53_BB_GATE_FAIL: IDMAC_NONCOHERENT_RING must be 0 for retention BB (or set CMD53_BB_ALLOW_IDMAC_NC=1)" >&2
			exit 1
		fi
	fi
	if [[ "${ESPHOSTED_TX_LEDGER:-0}" != "0" ||
	      "${TCP22_LEDGER:-0}" != "0" ||
	      "${SSH_LEDGER:-0}" != "0" ||
	      "${ESPHOSTED_DIAGNOSTICS:-0}" != "0" ]]; then
		echo "CMD53_BB_GATE_FAIL: TX/TCP/SSH ledger and diagnostics must be 0 for retention BB" >&2
		exit 1
	fi
	[[ -n "${CMD53_BB_PA:-}" ]] || {
		echo "CMD53_BB_GATE_FAIL: CMD53_BB_PA unset" >&2
		exit 1
	}
	[[ -n "${CMD53_BB_0052_SHA256:-}" ]] || {
		echo "CMD53_BB_GATE_FAIL: CMD53_BB_0052_SHA256 unset" >&2
		exit 1
	}
	[[ -n "${CMD53_BB_0053_SHA256:-}" ]] || {
		echo "CMD53_BB_GATE_FAIL: CMD53_BB_0053_SHA256 unset" >&2
		exit 1
	}
fi
patches=(
	0000-esp32-serial-resurrect.patch
	0001-riscv-esp32p4-baseline.patch
	0010-mm-nommu-userspace-pool.patch
	0014-riscv-signal-mcause-hardening.patch
	0015-riscv-esp32p4-cache-thunk-hardening.patch
	0019-watchdog-esp32p4-mwdt.patch
	0022-esp32p4-systimer-level-trigger.patch
	0023-riscv-esp32p4-force-mpie-user-return.patch
	0024-riscv-esp32p4-early-uart-marker.patch
		0025-esp32p4-usb-jtag-earlycon.patch
		0026-riscv-esp32p4-boot-markers.patch
		0027-headless-uart-console.patch
		0028-esp32p4-usb-serial-jtag-acm.patch
		0062-esp32p4-usb-acm-tx-bounded-poll.patch
		0080-esp32-acm-tx-irq-lock.patch
		0082-esp32-acm-tx-irq-console.patch
		0105-esp32-acm-recommit-lost-commit.patch
		0063-dwc2-force-pio.patch
	0031-riscv-esp32p4-m-mode-userspace.patch
)
if ! $c68_profile; then
	patches+=(0016-clocksource-esp32p4-systimer-hardening.patch)
fi
# m3-lab only: MWDT feed observe markers (timeout/policy unchanged).
# m3-lab only: TCP/22 bidirectional progress ledger (0024-C2; observe-only).
# It hooks hot TCP paths and emits KERN_EMERG records, so keep it opt-in:
# leaving it enabled during an SSH command can starve this NOMMU target's
# watchdog even though the patch is logically behavior-neutral.
if $lab_profile; then
	patches+=(0035-esp32p4-wdt-feed-observe.patch)
	if [[ "${TCP22_LEDGER:-0}" == "1" ]]; then
		patches+=(0036-tcp22-bidirectional-ledger.patch)
	fi
fi
# pstore (m3-lab default): ramoops would vmap() its PSRAM buffer, which is BUG()
# on NOMMU (#26).
if [[ -n "$pstore_identity" ]]; then
	patches+=(0065-pstore-ram-nommu.patch)
fi
# NOMMU execmem ignores its range; drop the false "module loading will
# fail" warning (#12).
patches+=(0069-execmem-nommu-quiet.patch)
patches+=(0070-nommu-pool-multi-region.patch)
# NOMMU access_ok() accepts only PSRAM, so a bad user pointer is EFAULT
# instead of a kernel fault (vi froze the board on open(NULL)).
patches+=(0071-nommu-access-ok.patch)
# /sys/kernel/board/boot_commit writes a staged /boot image to the
# inactive A/B slot at once, so a USB drive edit needs no reboot.
patches+=(0072-esp32p4-bootflash.patch)
# Keep the 6.18 preemption model on 7.2: upstream 7dadeaa6e851 restricts
# PREEMPT_NONE to ARCH_NO_PREEMPT arches, so riscv would silently get
# PREEMPT_LAZY.  Select ARCH_NO_PREEMPT so PREEMPT_NONE remains available.
patches+=(0074-72-no-preempt.patch)
# 7.2's f_op->mmap_prepare conversion requests an MMAP_REMAP_PFN action
# that the NOMMU action backend rejects with -EINVAL, breaking /dev/mem
# mmap (devmem tool, boot-shim staging area).  Skip the action on NOMMU;
# NOMMU_MAP_DIRECT already places the VMA at the physical address.
patches+=(0075-nommu-devmem-mmap.patch)
# /sys/kernel/board/nommu_pool reports pool total/used/largest_free and
# the alloc_fail/fallback counters, so NOMMU pool exhaustion is observable
# without aggregating /proc/*/maps (#40).
patches+=(0076-nommu-pool-sysfs.patch)
# A signal handler returns through the kernel's own rt_sigreturn code, not a
# copy on the user stack that needs an icache flush on every CPU (#44).
patches+=(0083-esp32p4-sigreturn-in-kernel.patch)
# The C6's SDIO interrupt work is the first hop of every RX packet; run it
# on system_highpri_wq so it is not queued behind CPU-bound work (#43).
patches+=(0084-mmc-sdio-irq-highpri.patch)
# #35 debug: dw_mmc.fiford_mode picks how PIO reads take words from the
# FIFO; 0 (the default) is upstream.
patches+=(0085-dw-mmc-fiford-mode.patch)
# #35: dw_mmc.es_dma_threshold lets short transfers use IDMAC, since the
# P4 FIFO does not pop on CPU reads; -1 (the default) is upstream.
patches+=(0086-dw-mmc-dma-threshold.patch)
# #35: with espressif,fifo-no-pop in the DT, reads that would go PIO take
# IDMAC through an aligned bounce buffer (dw_mmc.es_fifo_bounce overrides).
patches+=(0087-dw-mmc-fifo-bounce.patch)
# #35: same bounce for writes - preventive: raw PIO writes measured
# correct, but keep production traffic off the CPU FIFO in both
# directions (dw_mmc.es_fifo_bounce_wr overrides the write side only).
patches+=(0088-dw-mmc-fifo-bounce-write.patch)
# #51 experiment: switch the NOMMU user pool from first-fit to best-fit.
if [[ "${NOMMU_POOL_BESTFIT:-0}" == "1" ]]; then
	patches+=(0089-nommu-pool-best-fit.patch)
fi
# #51 experiment: user-alloc reserve/watermark on the NOMMU user pool.
if [[ "${NOMMU_USER_RESERVE:-0}" == "1" ]]; then
	patches+=(0090-nommu-user-reserve.patch)
	# #42: a reserve-denied user alloc at/above the bFLT-exec order
	# fails ENOMEM directly instead of storming the buddy allocator.
	# Depends on 0090's gate; applies last by filename order.
	patches+=(0103-nommu-user-denied-nofallback.patch)
	# #42: a pure reserve refusal is policy, not an error -- log it
	# info-ratelimited and keep it (and the binfmt_flat ENOMEM echo)
	# off the loglevel-4 panel console.  Needs 0103's flag and
	# 0090/0091's classifier; applies last by filename order.
	patches+=(0104-nommu-reserve-refusal-info.patch)
fi
# #50 round 4: PR_SET_SYSTEM_WORK lets system scripts clear the ancestry
# user-mark (console/SSH-started restarts).  Needs 0090's classifier.
if [[ "${NOMMU_SYSTEM_MARK:-0}" == "1" ]]; then
	if [[ "${NOMMU_USER_RESERVE:-0}" != "1" ]]; then
		echo "NOMMU_SYSTEM_MARK requires NOMMU_USER_RESERVE=1" >&2
		exit 1
	fi
	patches+=(0091-nommu-user-sysmark.patch)
fi
# physmap sizes a non-pow2 mtd-rom reg down to the next lower power of
# two only for the addr-gpios aperture; with no gpios map the resource
# at its exact size or a >4 MiB rootfs cannot be mounted.
patches+=(0092-physmap-exact-size.patch)
# #56: /sys/kernel/board/deep_sleep, wake_reason, wake_info and
# sleep_memory; the boot shim does the sleep itself.
patches+=(0093-esp32p4-deep-sleep.patch)
# C67-L2-STAGE: observe-only SMP breadcrumbs in smpboot.c (no behaviour change).
if [[ "${C67_SMP_STAGE:-0}" == "1" || "${C68_CLEAN_RELEASE:-0}" == "1" ]]; then
	patches+=(0037-c67-l2-stage-smpboot.patch)
fi
# C68-CLEAN-RELEASE: Linux spinwait writes GO to boot-shim c68_release after bootdata.
if [[ "${C68_CLEAN_RELEASE:-0}" == "1" ]]; then
	patches+=(0038-c68-clean-release-spinwait.patch)
	patches+=(0039-c68-clean-release-smpboot.patch)
	patches+=(0040-esp32p4-ipi-provider.patch)
	patches+=(0041-esp32p4-ipi-driver.patch)
	patches+=(0042-esp32p4-systimer-cpu1.patch)
	patches+=(0066-esp32p4-clic-smp-routing.patch)
	# Tab5 #6: the boot shim leaves its own interrupt routes behind (the
	# brown-out detector on slot 16, the CPU0 IPI slot); drop them when the
	# CLIC initializes.  Builds on 0066's two matrix banks.
	patches+=(0098-esp32p4-clic-drop-boot-routes.patch)
	patches+=(0067-esp32p4-cache-sync-smp-lock.patch)
	# #5 diagnostic: report a CPU that stops taking interrupts (ES_DEAF).
	if [[ "${C68_DEAF_TRACE:-0}" == "1" ]]; then
		patches+=(0068-esp32p4-deaf-cpu-trace.patch)
	fi
	# #5 diagnostic: per-CPU trap/mret rings + CPU0 watch (ES5_WATCH).
	# Records the mcause each mret restores and counts nonzero MPIL.
	if [[ "${C68_MRET_TRACE:-0}" == "1" ]]; then
		patches+=(0077-esp32p4-mret-trace.patch)
	fi
	# #5 mitigation: MWDT-restart the chip when CPU1 stops taking
	# interrupts (ES5_RESET), so a latched boot becomes one retry.
	if [[ "${C68_DEAF_RESET:-0}" == "1" ]]; then
		patches+=(0078-esp32p4-deaf-reset.patch)
	fi
	if [[ "${C68_TIMER_OBSERVE:-0}" == "1" ]]; then
		patches+=(0044-esp32p4-systimer-observe-cpu1.patch)
	fi
		if [[ "${C68_TIMER_LOCK:-0}" == "1" ]]; then
			patches+=(0045-esp32p4-systimer-st-conf-lock.patch)
		fi
		if [[ "${C68_CONTEXT_OBSERVE:-0}" == "1" ]]; then
			patches+=(0046-esp32p4-cpu1-context-observe.patch)
		fi
		if [[ "${C68_ILLEGAL_OBSERVE:-0}" == "1" ]]; then
			patches+=(0047-esp32p4-cpu1-illegal-observe.patch)
		fi
		if [[ "${C68_L3_SMOKE:-0}" == "1" ]]; then
			patches+=(0048-esp32p4-l3-smoke-endpoint.patch)
			patches+=(0049-esp32p4-l3-smoke-workqueue.patch)
		fi
	if [[ "${TSENS_LINUX:-0}" == "1" ]]; then
		patches+=(0050-thermal-esp32p4-add-lp-tsens-driver.patch)
	fi
fi
# #5: drop the CLIC interrupt level at IRQ entry so an interrupt that ends
# in schedule() cannot leave the hart deaf.  The latch hits one CPU as well
# as two (a killed busy task left CPU0 deaf until the MWDT reset).
if [[ "${C68_IRQ_LEVEL0:-1}" == "1" ]]; then
	patches+=(0079-esp32p4-irq-level-drop.patch)
fi
# #5: clear MEXSTATUS.EXPT_VLD at exception entry.  A system call that ends
# in schedule() can resume a task through an interrupt return, which leaves
# the bit set, and that task's next fault locks the core up.
if [[ "${C68_EXPT_CLEAR:-1}" == "1" ]]; then
	patches+=(0081-esp32p4-expt-clear.patch)
fi
if $network_profile; then
	patches+=(0002-gpio-esp32p4.patch)
	patches+=(0007-mmc-dw_mmc-esp32p4-fixes.patch)
	# PIO is the default for m2/m3 while the NOMMU DMA ring is under
	# validation; m3-lab defaults to DMA (see the profile block above).  Set
	# SDIO_FORCE_PIO=0 for the board-side DMA comparison; all other
	# transport patches remain identical.
	if [[ "${SDIO_FORCE_PIO:-1}" != "0" ]]; then
		patches+=(0008-dw-mmc-force-pio.patch)
	fi
	patches+=(0009-dw-mmc-divider0.patch)
	patches+=(0010-dw-mmc-cmd53-status.patch)
	patches+=(0011-dw-mmc-idmac-rx-diagnostics.patch)
	# Descriptor-coherency A/B.  Off by default so the confirmed no-0010 DMA
	# baseline is what an unqualified build reproduces; set
	# IDMAC_DESC_INVALIDATE=1 for the single-variable experiment
	# that invalidates one descriptor cache line before each des0 re-read.
	if [[ "${IDMAC_DESC_INVALIDATE:-0}" == "1" ]]; then
		patches+=(0012-dw-mmc-idmac-desc-invalidate.patch)
	fi
	# Production descriptor-ring fix.  Replaces the devm_kzalloc +
	# virt_to_phys fallback with dma_alloc_noncoherent() and explicit
	# bidirectional ownership transitions.  It rewrites the same OWN polls
	# 0012 rewrites, so the two are mutually exclusive by construction.
	if [[ "${IDMAC_NONCOHERENT_RING:-0}" == "1" ]]; then
		if [[ "${IDMAC_DESC_INVALIDATE:-0}" == "1" ]]; then
			echo "IDMAC_NONCOHERENT_RING and IDMAC_DESC_INVALIDATE are mutually exclusive" >&2
			exit 1
		fi
		patches+=(0013-dw-mmc-idmac-noncoherent-ring.patch)
	fi
	# CMD53-RX descriptor-chunk diagnostic.  Stacks on the 0013 noncoherent
	# ring (it edits the same descriptor-fill helper 0013 introduces), so
	# it requires 0013 rather than being independently selectable.  Its own
	# runtime parameter, cmd53_rx_desc_bytes, defaults to 0 and
	# must be left at that default here; this variable only controls
	# whether the patch is staged into the kernel source at all.
	if [[ "${CMD53_RX_DESC_BYTES:-0}" == "1" ]]; then
		if [[ "${IDMAC_NONCOHERENT_RING:-0}" != "1" ]]; then
			echo "CMD53_RX_DESC_BYTES requires IDMAC_NONCOHERENT_RING=1" >&2
			exit 1
		fi
		patches+=(0014-dw-mmc-idmac-cmd53-rx-desc-bytes.patch)
	fi
	# Experiment B: error-only CMD53 / DW-MMC provenance capsule.  Replaces
	# the 0010 per-data-error printk with one ES_MMC record after failed
	# request completion (cmd_err/data_err/status/idsts/elapsed_us).
	# Successful CMD53 stays silent.  Off by default.
	if [[ "${DW_MMC_CMD53_ERR_PROV:-0}" == "1" ]]; then
		if [[ "${CMD53_RETENTION_BB:-0}" == "1" ]]; then
			echo "DW_MMC_CMD53_ERR_PROV and CMD53_RETENTION_BB are mutually exclusive" >&2
			exit 1
		fi
		patches+=(0051-dw-mmc-cmd53-err-provenance.patch)
	fi
	# Experiment C/0053: retention black-box.  Template keeps 0xBBDEAD01u; only
	# nm-rendered copies from build-cmd53-bb.sh may be applied.
	if [[ "${CMD53_RETENTION_BB:-0}" == "1" ]]; then
		if [[ -z "${KERNEL_PATCH_OVERRIDE_DIR:-}" ]]; then
			echo "CMD53_BB_GATE_FAIL: use linux/build-cmd53-bb.sh (nm-rendered 0052/0053/0054 required)" >&2
			exit 1
		fi
		patches+=(0052-dw-mmc-cmd53-retention-bb.patch)
		patches+=(0053-mmc-cmd53-post-bb.patch)
		if [[ "${BOARD_WDT_CRASH_CAPSULE:-1}" == "1" ]]; then
			patches+=(0054-wdt-crash-capsule.patch)
			# A requested reboot must not record a WDT capsule (#19).
			patches+=(0064-wdt-restart-no-capsule.patch)
		else
			echo "CMD53_BB_WARN: skipping 0054 crash capsule (BOARD_WDT_CRASH_CAPSULE=0)" >&2
		fi
		if [[ "$stacktrace_diagnostics" == "1" ]]; then
			patches+=(0056-wdt-stacktrace.patch)
		fi
		if [[ "${BOARD_WDT_BEAT_BREADCRUMB:-1}" == "1" ]]; then
			if [[ "${BOARD_WDT_CRASH_CAPSULE:-1}" == "1" ]]; then
				patches+=(0057-wdt-beat-breadcrumb.patch)
			else
				# 0057 depends on 0054 crash-capsule context. Instrument C
				# on the 184.5s epoch uses 0058 against 0019+0035 only.
				patches+=(0058-wdt-beat-nocapsule.patch)
			fi
		else
			echo "CMD53_BB_WARN: skipping 0057/0058 beat breadcrumb (BOARD_WDT_BEAT_BREADCRUMB=0)" >&2
		fi
		if [[ "$wdt_inject" == "1" ]]; then
			patches+=(0059-wdt-inject.patch)
		else
			echo "CMD53_BB_WARN: skipping 0059 WDT injector (BOARD_WDT_INJECT=0)" >&2
		fi
	fi
	patches+=(0055-sdio-clock-attest.patch)
	# CMD53 write that gets CMD_DONE but never DATA_OVER: arm the existing
	# software DTO timer for SEND as well as RECV (recv-only left TX unbounded).
	patches+=(0060-dw-mmc-tx-software-dto.patch)
	# 0060 only arms from BH wait sites. If BH does not re-enter after
	# CMD_DONE, arm the same timer from the write CMD_DONE IRQ instead.
	patches+=(0061-dw-mmc-tx-dto-on-cmd-done.patch)
fi
# Diodes PI4IOE5V6408 8-bit I2C GPIO expander (Tab5 has two at
# 0x43/0x44).  Board-agnostic: the patch applies to every build but
# only lights up where a DT node claims the chip.
patches+=(0100-gpio-pi4ioe5v6408.patch)
# ESP32-P4 LEDC PWM (Tab5 uses channel 0 for the LCD backlight boost).
patches+=(0101-pwm-esp32p4-ledc.patch)
# /sys/kernel/board/bootfat: the shim's CRC-verdict for the boot FAT
# (#43).  Board-agnostic; the DTB property only exists on new DTBs.
patches+=(0102-bootfat-sysfs.patch)
patches+=(0106-usb-backing-write-seq.patch)
for patch_name in "${patches[@]}"; do
	if [[ "$patch_name" == 0000-esp32-serial-resurrect.patch ||
	      "$patch_name" == 0022-esp32p4-systimer-level-trigger.patch ||
	      "$patch_name" == 0024-riscv-esp32p4-early-uart-marker.patch ||
	      "$patch_name" == 0025-esp32p4-usb-jtag-earlycon.patch ||
	      "$patch_name" == 0026-riscv-esp32p4-boot-markers.patch ||
	      "$patch_name" == 0027-headless-uart-console.patch ||
	      "$patch_name" == 0028-esp32p4-usb-serial-jtag-acm.patch ||
	      "$patch_name" == 0062-esp32p4-usb-acm-tx-bounded-poll.patch ||
	      "$patch_name" == 0080-esp32-acm-tx-irq-lock.patch ||
	      "$patch_name" == 0082-esp32-acm-tx-irq-console.patch ||
	      "$patch_name" == 0105-esp32-acm-recommit-lost-commit.patch ||
	      "$patch_name" == 0063-dwc2-force-pio.patch ||
	      "$patch_name" == 0008-dw-mmc-force-pio.patch ||
	      "$patch_name" == 0009-dw-mmc-divider0.patch ||
	      "$patch_name" == 0010-dw-mmc-cmd53-status.patch ||
	      "$patch_name" == 0011-dw-mmc-idmac-rx-diagnostics.patch ||
	      "$patch_name" == 0012-dw-mmc-idmac-desc-invalidate.patch ||
	      "$patch_name" == 0013-dw-mmc-idmac-noncoherent-ring.patch ||
	      "$patch_name" == 0014-dw-mmc-idmac-cmd53-rx-desc-bytes.patch ||
	      "$patch_name" == 0051-dw-mmc-cmd53-err-provenance.patch ||
	      "$patch_name" == 0052-dw-mmc-cmd53-retention-bb.patch ||
	      "$patch_name" == 0053-mmc-cmd53-post-bb.patch ||
	      "$patch_name" == 0054-wdt-crash-capsule.patch ||
	      "$patch_name" == 0057-wdt-beat-breadcrumb.patch ||
	      "$patch_name" == 0058-wdt-beat-nocapsule.patch ||
	      "$patch_name" == 0059-wdt-inject.patch ||
	      "$patch_name" == 0064-wdt-restart-no-capsule.patch ||
	      "$patch_name" == 0065-pstore-ram-nommu.patch ||
	      "$patch_name" == 0066-esp32p4-clic-smp-routing.patch ||
	      "$patch_name" == 0067-esp32p4-cache-sync-smp-lock.patch ||
	      "$patch_name" == 0068-esp32p4-deaf-cpu-trace.patch ||
	      "$patch_name" == 0069-execmem-nommu-quiet.patch ||
	      "$patch_name" == 0070-nommu-pool-multi-region.patch ||
	      "$patch_name" == 0071-nommu-access-ok.patch ||
	      "$patch_name" == 0072-esp32p4-bootflash.patch ||
	      "$patch_name" == 0077-esp32p4-mret-trace.patch ||
	      "$patch_name" == 0078-esp32p4-deaf-reset.patch ||
	      "$patch_name" == 0079-esp32p4-irq-level-drop.patch ||
	      "$patch_name" == 0081-esp32p4-expt-clear.patch ||
	      "$patch_name" == 0083-esp32p4-sigreturn-in-kernel.patch ||
	      "$patch_name" == 0084-mmc-sdio-irq-highpri.patch ||
	      "$patch_name" == 0085-dw-mmc-fiford-mode.patch ||
	      "$patch_name" == 0086-dw-mmc-dma-threshold.patch ||
	      "$patch_name" == 0087-dw-mmc-fifo-bounce.patch ||
	      "$patch_name" == 0100-gpio-pi4ioe5v6408.patch ||
	      "$patch_name" == 0101-pwm-esp32p4-ledc.patch ||
	      "$patch_name" == 0056-wdt-stacktrace.patch ||
	      "$patch_name" == 0055-sdio-clock-attest.patch ||
	      "$patch_name" == 0060-dw-mmc-tx-software-dto.patch ||
	      "$patch_name" == 0061-dw-mmc-tx-dto-on-cmd-done.patch ||
	      "$patch_name" == 0035-esp32p4-wdt-feed-observe.patch ||
	      "$patch_name" == 0036-tcp22-bidirectional-ledger.patch ||
	      "$patch_name" == 0037-c67-l2-stage-smpboot.patch ||
	      "$patch_name" == 0038-c68-clean-release-spinwait.patch ||
	      "$patch_name" == 0039-c68-clean-release-smpboot.patch ||
	      "$patch_name" == 0040-esp32p4-ipi-provider.patch ||
	      "$patch_name" == 0041-esp32p4-ipi-driver.patch ||
	      "$patch_name" == 0042-esp32p4-systimer-cpu1.patch ||
	      "$patch_name" == 0044-esp32p4-systimer-observe-cpu1.patch ||
	      "$patch_name" == 0045-esp32p4-systimer-st-conf-lock.patch ||
	      "$patch_name" == 0046-esp32p4-cpu1-context-observe.patch ||
	      "$patch_name" == 0047-esp32p4-cpu1-illegal-observe.patch ||
	      "$patch_name" == 0048-esp32p4-l3-smoke-endpoint.patch ||
	      "$patch_name" == 0049-esp32p4-l3-smoke-workqueue.patch ||
	      "$patch_name" == 0050-thermal-esp32p4-add-lp-tsens-driver.patch ]]; then
		src="${firmware_root}/linux/kernel-patches/${patch_name}"
	else
		src="${why_root}/patches/linux/${patch_name}"
	fi
	# kernel-7.2 carries 7.2-adapted versions of a few baseline patches under
	# linux/kernel-patches/ using their upstream names; a real file there
	# always wins over the locked WHY2025 copy (or its Git-object fallback).
	if [[ -f "${firmware_root}/linux/kernel-patches/${patch_name}" ]]; then
		src="${firmware_root}/linux/kernel-patches/${patch_name}"
	fi
	if [[ -f "$src" ]]; then
		override_src="${KERNEL_PATCH_OVERRIDE_DIR:-}/${patch_name}"
		if [[ -n "${KERNEL_PATCH_OVERRIDE_DIR:-}" && -f "$override_src" ]]; then
			cp -- "$override_src" "${patch_stage}/${patch_name}"
		else
			cp -- "$src" "${patch_stage}/${patch_name}"
		fi
	else
		# The locked WHY2025 submodule is intentionally sparse in a normal
		# checkout.  Read the patch from its Git object instead of requiring
		# callers to mutate submodule sparse-checkout state.
		[[ "$src" == "${why_root}/"* ]] || {
			echo "missing project patch: $src" >&2
			exit 1
		}
		git -C "$why_root" show "HEAD:patches/linux/${patch_name}" \
			>"${patch_stage}/${patch_name}" || {
			echo "missing reference patch in locked Git object: $src" >&2
			exit 1
		}
	fi
done
# Tab5 board kernel patches (linux/tab5/*.patch) apply only to the
# Tab5 kernel: the DSI-scanout GDMA auto-reload keeper, the simplefb
# cache-flush ops, the ST7123 touch driver, and the esp32p4-gpio
# single-bit-direction fix (0097) are meaningless on Stamp boards and
# must not leak into the shared patch stage.  They stage in glob
# order, so they apply after kernel-patches/0002-gpio-esp32p4.patch.
if [[ "${ES_BOARD:-stamp-p4}" == "tab5" ]]; then
	tab5_patches=()
	for p in "${script_dir}/tab5/"*.patch; do
		[[ -f "$p" ]] || continue
		cp -- "$p" "${patch_stage}/$(basename "$p")"
		tab5_patches+=("$(basename "$p")")
	done
fi
printf '%s\n' "why2025 reference commit: $(git -C "$why_root" rev-parse HEAD)" >"${patch_stage}/SOURCE.txt"
printf '%s\n' "selected baseline patches: ${patches[*]}" >>"${patch_stage}/SOURCE.txt"
printf '%s\n' "tab5 board patches: ${tab5_patches[*]:-none}" >>"${patch_stage}/SOURCE.txt"
printf '%s\n' "sdio-default-mhz: ${sdio_default_mhz}" >>"${patch_stage}/SOURCE.txt"
printf '%s\n' "wdt-test-timeout-s: ${wdt_test_timeout_s}" >>"${patch_stage}/SOURCE.txt"
printf '%s\n' "wdt-test-no-feed: ${wdt_test_no_feed}" >>"${patch_stage}/SOURCE.txt"
printf '%s\n' "stacktrace-diagnostics: ${stacktrace_diagnostics}" >>"${patch_stage}/SOURCE.txt"
printf '%s\n' "esp-hosted-cmd52-trace: ${cmd52_trace}" >>"${patch_stage}/SOURCE.txt"
printf '%s\n' "esp-hosted-cmd52-marker: ${cmd52_marker}" >>"${patch_stage}/SOURCE.txt"
printf '%s\n' "esp-hosted-cmd52-shot-gate: ${cmd52_marker}" >>"${patch_stage}/SOURCE.txt"
printf '%s\n' "c68-maxcpus: ${C68_MAXCPUS:-1}" >>"${patch_stage}/SOURCE.txt"
printf '%s\n' "c68-mret-trace: ${C68_MRET_TRACE:-0}" >>"${patch_stage}/SOURCE.txt"
printf '%s\n' "c68-deaf-reset: ${C68_DEAF_RESET:-0}" >>"${patch_stage}/SOURCE.txt"
printf '%s\n' "c68-irq-level0: ${C68_IRQ_LEVEL0:-1}" >>"${patch_stage}/SOURCE.txt"
printf '%s\n' "c68-expt-clear: ${C68_EXPT_CLEAR:-1}" >>"${patch_stage}/SOURCE.txt"

# Linux 6.12+ expects out-of-tree DTS overlays to retain their vendor
# directory and Makefile.  Keep the board DTS single-sourced in Git, then
# materialize that tiny vendor tree in generated output for Buildroot.
rm -rf -- "$dts_stage"
mkdir -p -- "${dts_stage}/espressif"
cp -- "${firmware_root}/linux/dts/${dts_base}.dts" \
	"${dts_stage}/espressif/${dts_base}.dts"
if [[ "$wdt_test_timeout_s" != "0" ]]; then
	python3 - "${dts_stage}/espressif/${dts_base}.dts" \
		"$wdt_test_timeout_s" "$wdt_test_no_feed" <<'PY'
from pathlib import Path
import sys

path = Path(sys.argv[1])
timeout, no_feed = sys.argv[2:]
text = path.read_text(encoding="utf-8")
needle = ' idle=poll";'
params = f' esp32p4_wdt.test_timeout_s={timeout}'
if no_feed == "1":
    params += " esp32p4_wdt.test_no_feed=1"
replacement = f' idle=poll{params}";'
if text.count(needle) != 1:
    raise SystemExit(
        "WDT_TEST_GATE_FAIL: expected exactly one unmodified bootargs terminator"
    )
path.write_text(text.replace(needle, replacement, 1), encoding="utf-8", newline="\n")
PY
fi
if [[ -n "$sdio_max_identity" ]]; then
	dts_file="${dts_stage}/espressif/${dts_base}.dts"
	[[ $(grep -c 'max-frequency = <40000000>;' "$dts_file") == 1 ]] || {
		echo "SDIO_MAX_GATE_FAIL: expected exactly one 40 MHz max-frequency in the DTS" >&2
		exit 1
	}
	sed -i "s/max-frequency = <40000000>;/max-frequency = <${SDIO_MAX_KHZ}000>;/" "$dts_file"
fi
if [[ -n "$pstore_identity" ]]; then
	# 64 KB just below the boot-update request page; the boot-shim does not
	# load anything there (kernel 0x48000000, DTB 0x48800000, boot FAT
	# 0x499c0000).
	dts_file="${dts_stage}/espressif/${dts_base}.dts"
	[[ $(grep -c 'linux_nommu_pool: nommu-userspace-pool@49a00000 {' "$dts_file") == 1 ]] || {
		echo "PSTORE_GATE_FAIL: nommu pool node not found in the DTS" >&2
		exit 1
	}
	sed -i '/linux_nommu_pool: nommu-userspace-pool@49a00000 {/i\
		ramoops@499af000 {\
			compatible = "ramoops";\
			reg = <0x499af000 0x00010000>;\
			record-size = <0x4000>;\
			console-size = <0x8000>;\
			ecc-size = <16>;\
		};\
' "$dts_file"
fi
cp -- "${firmware_root}/linux/${kernel_config_src}" "${kernel_config_fragment}"
grep -Fqx -- "CONFIG_SMP=n" "${firmware_root}/linux/${kernel_config_src}" || {
	echo "UP kernel config gate failed: source linux.config must keep CONFIG_SMP=n" >&2
	exit 1
}
if grep -q 'cpu@1' "${firmware_root}/linux/dts/${dts_base}.dts"; then
	echo "UP DTS gate failed: source ${dts_base}.dts must not contain cpu@1" >&2
	exit 1
fi
if $network_profile; then
	cat "${firmware_root}/linux/m2/kernel.config.fragment" >>"${kernel_config_fragment}"
fi
if $lab_profile; then
	cat "${firmware_root}/linux/m3-lab/kernel.config.fragment" >>"${kernel_config_fragment}"
fi
if [[ "$board" == "tab5" ]]; then
	cat >>"${kernel_config_fragment}" <<'EOF'

# Tab5 internal touch (appended after the profile fragments so it wins
# over their `# CONFIG_INPUT is not set`): GPIO bank 0 owns the touch INT
# (GPIO23) and SDA (GPIO31); the internal bus is bit-banged because this
# tree has no P4 I2C controller driver, and the ST712x controller is an
# evdev multitouch device (linux/tab5/0096).  GPIOLIB/GPIO_ESP32P4 repeat
# the m2 fragment lines so non-network Tab5 profiles work too.
CONFIG_GPIOLIB=y
CONFIG_GPIO_ESP32P4=y
CONFIG_I2C=y
CONFIG_I2C_GPIO=y
CONFIG_I2C_CHARDEV=y
CONFIG_INPUT=y
CONFIG_INPUT_EVDEV=y
CONFIG_INPUT_TOUCHSCREEN=y
CONFIG_TOUCHSCREEN_ST7123=y
# Alternate panel SKU: GT911 touch at 0x5d on the same internal bus
# (in-tree goodix.c; the node sits next to touch@55 and only one of the
# two is ever populated).
CONFIG_TOUCHSCREEN_GOODIX=y
# Ext.Port1 A164 keyboard: STM32 at 0x6d on the dedicated hw GPIO0/1
# pair (linux/tab5/0098); polled -- its bank-1 INT has no irq_chip.
# INPUT_KEYBOARD is spelled out because CONFIG_EXPERT drops its
# default y.
CONFIG_INPUT_KEYBOARD=y
CONFIG_KEYBOARD_TAB5=y
# PI4IOE5V6408 I2C expanders at 0x43/0x44 (linux/kernel-patches/0100):
# registered through gpio-regmap with no probe-time writes so the
# shim-programmed rails survive.  REGMAP_I2C and GPIO_REGMAP come in
# via Kconfig select.
CONFIG_GPIO_PI4IOE5V6408=y
# INA226 power monitor at 0x41 on the battery rail (5 mOhm shunt,
# see the DTS node).  HWMON is already on.
CONFIG_SENSORS_INA2XX=y
# BMI270 IMU at 0x68: probe request_firmware()s the Bosch init
# blob (/lib/firmware/bmi270-init-data.fw, shipped in the Tab5
# rootfs overlay).  BMI270 selects IIO_BUFFER/TRIGGERED_BUFFER.
CONFIG_IIO=y
CONFIG_BMI270=y
CONFIG_BMI270_I2C=y
# RX8130CE RTC at 0x32 (epson,rx8130 is handled by rtc-ds1307).
CONFIG_RTC_CLASS=y
CONFIG_RTC_DRV_DS1307=y
# Deprecated sysfs GPIO ABI so expander rails (EXT5V_EN, EXT_ANT_EN
# and friends) can be driven from the shell without shipping
# libgpiod tools on this minimal image (#35).
CONFIG_GPIO_SYSFS=y
# LCD backlight: LEDC channel 0 on GPIO22 via pwm-backlight (#32).
CONFIG_PWM=y
CONFIG_PWM_ESP32P4_LEDC=y
CONFIG_BACKLIGHT_CLASS_DEVICE=y
CONFIG_BACKLIGHT_PWM=y
# Safe poweroff through expander 0x44 P4 (PWROFF_PLUSE): the PMS150G
# power controller wants a 100 ms pulse ending idle, not a latched
# level -- a line left asserted makes the next power-on land in ROM
# download mode (0126 patch, DTS node tab5-pwroff).
CONFIG_POWER_RESET=y
CONFIG_POWER_RESET_TAB5_PWROFF=y
# /sys/class/power_supply (#31): "usb" = gpio-charger on the IP2326
# CHG_STAT line (expander 0x44 P6, the BSP's USB-C detect); "battery" =
# the tab5-battery driver over the INA226 (patch 0127, DTS node
# m5stack,tab5-battery).  POWER_SUPPLY itself is off in every fragment,
# so it has to be selected here.
CONFIG_POWER_SUPPLY=y
CONFIG_CHARGER_GPIO=y
CONFIG_BATTERY_TAB5=y
# USB-A host on the USB2.0 HS DWC @0x50000000 (#30): dwc2 in
# host-only mode (patch 0063 forces PIO -- no coherent DMA under
# NOMMU).  usb-storage + hid cover the first bring-up devices.
# The m3-lab fragment selects USB_DWC2_PERIPHERAL for the FS OTG
# gadget, but on Tab5 that node's FSLS PHY shares the I2S audio
# pads and stays disabled -- HOST is the only mode this board
# uses, so the choice is forced here (PERIPHERAL stays for
# Stamp-P4, where the gadget node is enabled).
CONFIG_USB_SUPPORT=y
CONFIG_USB=y
# CONFIG_USB_DWC2_PERIPHERAL is not set
CONFIG_USB_DWC2_HOST=y
CONFIG_SCSI=y
CONFIG_BLK_DEV_SD=y
CONFIG_USB_STORAGE=y
# The m2 fragment disables HID_SUPPORT outright ("nothing here speaks
# ethtool netlink" size trim); without it every HID_* option is
# invisible and USB_HID drops out of olddefconfig.
CONFIG_HID_SUPPORT=y
CONFIG_HID=y
CONFIG_HID_GENERIC=y
CONFIG_USB_HID=y
# microSD slot 0 over bit-banged SPI (#29): the slot sits on SDMMC
# slot-0's fixed pads (CLK43 CMD44 D0..3=39..42) which the dw_mmc
# instance cannot reach -- it already drives slot 1 (the C6).  The
# pads are plain GPIOs via IO_MUX, so spi-gpio + mmc_spi works.  #29
# swaps the controller node to spi-esp32p4-fastbb, a spi-bitbang clone
# whose pin pokes are single GPIO_OUT1_W1TS/W1TC/IN1 MMIO accesses; the
# spi-gpio driver stays enabled as a fallback path for the slot.
CONFIG_SPI=y
CONFIG_SPI_MASTER=y
CONFIG_SPI_BITBANG=y
CONFIG_SPI_GPIO=y
CONFIG_SPI_ESP32P4_FASTBB=y
CONFIG_MMC_SPI=y
# BLE HCI over SDIO (#34): the C6 firmware image already ships
# CONFIG_BT_ENABLED/CONTROLLER_ONLY/BLE_ONLY (C6_BT=1 default, C6_BT=0
# to opt out) and esp-hosted-ng's esp32_sdio.ko registers an hci_dev
# when the slave advertises ESP_BT_SDIO_SUPPORT.  Enabling the BT core
# is all the kernel needs; BlueZ userland is out of reach on NOMMU
# (bluez5_utils depends on BR2_USE_MMU), so hci0 is raw-socket only.
CONFIG_BT=y
CONFIG_BT_LE=y

# BLE keyboard (#41): ble-kbd's HOGP client feeds reports into the
# input layer through /dev/uhid; SMP crypto comes from the BT selects
# (CRYPTO_ECDH + CRYPTO_LIB_AES + CRYPTO_LIB_AES_CBC_MACS).
CONFIG_UHID=y
EOF
	cat >>"${kernel_config_fragment}" <<EOF

# bmi270 i2c probes before the rootfs is up, so its init-data blob must
# come from the built-in firmware pool, not /lib/firmware.  The blob
# itself still ships in rootfs-overlay-tab5 for the module-init retry
# path and tools that read it back.
CONFIG_EXTRA_FIRMWARE="bmi270-init-data.fw"
CONFIG_EXTRA_FIRMWARE_DIR="${firmware_root}/linux/m3-lab/rootfs-overlay-tab5/lib/firmware"
EOF
fi
if [[ -n "$pstore_identity" ]]; then
	cat >>"${kernel_config_fragment}" <<'EOF'

# ramoops in reserved PSRAM (m3-lab default, #26).
CONFIG_PSTORE=y
CONFIG_PSTORE_RAM=y
CONFIG_PSTORE_CONSOLE=y
CONFIG_PSTORE_DEFLATE_COMPRESS=n
# Root-only /proc/sysrq-trigger for a deliberate panic in the smoke test.
CONFIG_MAGIC_SYSRQ=y
CONFIG_MAGIC_SYSRQ_DEFAULT_ENABLE=0x0
EOF
fi
if [[ "$stacktrace_diagnostics" == "1" ]]; then
	cat >>"${kernel_config_fragment}" <<'EOF'

# P4-only stacktrace/CMD52 diagnostic image.
CONFIG_STACKTRACE=y
CONFIG_KALLSYMS=y
CONFIG_KALLSYMS_ALL=y
CONFIG_DEBUG_INFO_DWARF4=y
CONFIG_FRAME_POINTER=y
EOF
fi
cat >>"${kernel_config_fragment}" <<'EOF'

# Paired with 0074-72-no-preempt.patch (ARCH_NO_PREEMPT):
# keep the 6.18 preemption model through olddefconfig on 7.2.
CONFIG_PREEMPT_NONE=y
EOF
if $c68_profile; then
	cat "${firmware_root}/linux/c68/linux.config.fragment" >>"${kernel_config_fragment}"
	if [[ "$board" == "tab5" ]]; then
		cat >>"${kernel_config_fragment}" <<'EOF'

# Tab5: the C68 fragment above re-selects USB_DWC2_PERIPHERAL for the
# boot-FS gadget, but on this board the FS OTG node stays disabled
# (FSLS PHY shares the I2S pads) and the Type-A port @0x50000000 is
# the only dwc2 user -- it needs HOST.  Keep this override last.
# CONFIG_USB_DWC2_PERIPHERAL is not set
CONFIG_USB_DWC2_HOST=y
EOF
	fi
	if $c68_top_profile; then
		cat >>"${kernel_config_fragment}" <<'EOF'

# C68 top/stress profiles need a live ttyGS1 askfirst shell on COM10.
CONFIG_SERIAL_ESP32_ACM=y
EOF
	fi
	cat >>"${kernel_config_fragment}" <<'EOF'

# Ensure USB-Serial-JTAG ACM driver is always built-in so ttyGS1 console is functional
CONFIG_SERIAL_ESP32_ACM=y
CONFIG_SERIAL_ESP32_ACM_CONSOLE=y
EOF
	if [[ "${TSENS_LINUX:-0}" == "1" ]]; then
		cat >>"${kernel_config_fragment}" <<'EOF'

# Experimental ESP32-P4 LP-TSENS bring-up.
CONFIG_THERMAL=y
CONFIG_THERMAL_OF=y
CONFIG_ESP32P4_TSENS=y
EOF
	fi
	python3 "${firmware_root}/linux/c68/insert_cpu1.py" \
		"${dts_stage}/espressif/${dts_base}.dts" \
		"${firmware_root}/linux/c68/cpu1.dts.inc" \
		"${firmware_root}/linux/c68/ipi.dts.inc"
	if [[ "${C68_MAXCPUS:-1}" == "2" ]]; then
		# #5: let CPU1 come up (the C68 default).  "maxcpus=1" ->
		# "maxcpus=2" is a same-length rewrite, so the DTB layout is
		# unchanged.  Update both sources: the DT bootargs win on this
		# kernel (CONFIG_CMDLINE_FORCE is unset); the CONFIG_CMDLINE
		# copy stays in sync.
		[[ $(grep -c 'maxcpus=1' "${dts_stage}/espressif/${dts_base}.dts") == 1 ]] || {
			echo "MAXCPUS_GATE_FAIL: expected exactly one maxcpus=1 in the staged DTS" >&2
			exit 1
		}
		[[ $(grep -c 'maxcpus=1' "${kernel_config_fragment}") == 1 ]] || {
			echo "MAXCPUS_GATE_FAIL: expected exactly one maxcpus=1 in the staged config" >&2
			exit 1
		}
		sed -i 's/maxcpus=1/maxcpus=2/' \
			"${dts_stage}/espressif/${dts_base}.dts"
		sed -i 's/maxcpus=1/maxcpus=2/' "${kernel_config_fragment}"
	fi
else
	if grep -q 'cpu@1' "${dts_stage}/espressif/${dts_base}.dts"; then
		echo "UP DTS gate failed: staged DTB source contains cpu@1" >&2
		exit 1
	fi
	if grep -Fqx -- "CONFIG_SMP=y" "${kernel_config_fragment}"; then
		echo "UP kernel config gate failed: staged fragment enabled SMP" >&2
		exit 1
	fi
fi
# Keep the stock profile unless a single scheduler experiment is requested.
case ",${P4_KERNEL_LAB:-}," in
	*,reserve,*|*,reservebits,*)
		[[ ${NOMMU_USER_RESERVE:-0} == 1 ]] || exit 2
		cp "$script_dir/experiments/0150-reserve.patch" "$patch_stage/"
		if [[ ",$P4_KERNEL_LAB," == *,reservebits,* ]]; then
			cp "$script_dir/experiments/0151-reserve-bits.patch" "$patch_stage/"
		fi ;;
esac
if [[ ",${P4_KERNEL_LAB:-}," == *,smallfirst,* ]]; then
	cp "$script_dir/experiments/0154-pool-order.patch" "$patch_stage/"
fi
if [[ ",${P4_KERNEL_LAB:-}," == *,irqcost,* ]]; then
	cp "$script_dir/experiments/0155-irqcost.patch" "$patch_stage/"
fi
if [[ ",${P4_KERNEL_LAB:-}," == *,zba,* ]]; then
	cp "$script_dir/experiments/0157-zba.patch" "$patch_stage/"
fi
if [[ ",${P4_KERNEL_LAB:-}," == *,depth32,* ]]; then
	cp "$script_dir/experiments/0159-loop-depth.patch" "$patch_stage/"
fi
if [[ -n "${P4_KERNEL_LAB:-}" ]]; then
	$lab_profile && $c68_profile || { echo 'P4_KERNEL_LAB requires C68 m3-lab' >&2; exit 1; }
	python3 "$script_dir/tools/kernel-lab.py" "$kernel_config_fragment" "$P4_KERNEL_LAB"
fi
case "${P4_KERNEL_TRIM:-none}" in
	none) ;;
	bfq|kyber|both)
		$lab_profile || { echo 'P4_KERNEL_TRIM requires m3-lab' >&2; exit 1; }
		python3 "${script_dir}/tools/trim-schedulers.py" "$kernel_config_fragment" "$P4_KERNEL_TRIM" ;;
	*) echo 'P4_KERNEL_TRIM must be none/bfq/kyber/both' >&2; exit 1 ;;
esac
cat >"${dts_stage}/espressif/Makefile" <<EOF
# SPDX-License-Identifier: GPL-2.0-only
dtb-\$(CONFIG_ARCH_ESPRESSIF) += ${dts_base}.dtb
EOF

make_args=(
	-C "$buildroot_for_make"
	O="$br_output"
	BR2_EXTERNAL="$external_root"
	BR2_LINUX_KERNEL_PATCH="$patch_stage"
	BR2_LINUX_KERNEL_CUSTOM_DTS_DIR="$dts_stage"
	BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES="$kernel_config_fragment"
	BR2_LINUX_KERNEL_CUSTOM_TARBALL=y
	BR2_LINUX_KERNEL_CUSTOM_TARBALL_LOCATION="file://${linux_tarball}"
)
if [[ -n ${CCACHE_DIR:-} ]]; then
	# Keep cache storage outside the repository and make the location explicit
	# for container/CI callers.  Without this opt-in, Buildroot's default is
	# the invoking user's home directory and is often ephemeral in a container.
	export BR2_CCACHE_DIR="${CCACHE_DIR}"
	make_args+=(BR2_CCACHE_DIR="${CCACHE_DIR}")
fi
if $network_profile; then
	# The package source is selected from the same locked source root as
	# Buildroot.  This keeps the profile usable with either --vendor or the
	# external source cache while keeping the upstream tree out of Git.
	make_args+=(ESP_HOSTED_NG_SITE="${hosted_root}")
	make_args+=(BR2_DL_DIR="${buildroot_root}/dl")
fi

if [[ -n ${BUILDROOT_JLEVEL:-} ]]; then
	case "$BUILDROOT_JLEVEL" in
		''|*[!0-9]*|0)
			echo "BUILDROOT_JLEVEL must be a positive integer" >&2
			exit 2
			;;
	esac
	make_args+=("BR2_JLEVEL=${BUILDROOT_JLEVEL}")
fi

# sdio-max-khz is left out of profile_identity: it only edits the staged DTS,
# and a profile change cleans the whole output, toolchain included.  The DTS
# stamp below rebuilds just the kernel and DTB instead.

# Retention BB PA / rendered-0052 digest must be part of identity so a reused
# Buildroot tree cannot keep a kernel built against a previous nm PA.
cmd53_bb_pa_id="${CMD53_BB_PA:-none}"
cmd53_bb_0052_sha_id="${CMD53_BB_0052_SHA256:-none}"
cmd53_bb_0053_sha_id="${CMD53_BB_0053_SHA256:-none}"
cmd53_bb_0054_sha_id="${CMD53_BB_0054_SHA256:-none}"
profile_identity="profile-contract=21 profile=${profile} network=${network_profile} ssh=${ssh_profile} lab=${lab_profile} sdio-default-mhz=${sdio_default_mhz} wdt-test-timeout-s=${wdt_test_timeout_s} wdt-test-no-feed=${wdt_test_no_feed} stacktrace-diagnostics=${stacktrace_diagnostics} stacktrace-module-debug-strip=${stacktrace_diagnostics} esp-hosted-cmd52-trace=${cmd52_trace} esp-hosted-cmd52-marker=${cmd52_marker} ssh-ledger=${SSH_LEDGER:-0} tcp22-ledger=${TCP22_LEDGER:-0} esp-hosted-tx-ledger=${ESPHOSTED_TX_LEDGER:-0} esp-hosted-diagnostics=${ESPHOSTED_DIAGNOSTICS:-0} dw-mmc-cmd53-err-prov=${DW_MMC_CMD53_ERR_PROV:-0} cmd53-retention-bb=${CMD53_RETENTION_BB:-0} cmd53-bb-allow-pio=${cmd53_bb_allow_pio} cmd53-bb-pa=${cmd53_bb_pa_id} cmd53-bb-0052-sha=${cmd53_bb_0052_sha_id} cmd53-bb-0053-sha=${cmd53_bb_0053_sha_id} cmd53-bb-0054-sha=${cmd53_bb_0054_sha_id} force-pio=${SDIO_FORCE_PIO:-1} idmac-inv=${IDMAC_DESC_INVALIDATE:-0} idmac-nc=${IDMAC_NONCOHERENT_RING:-0} cmd53-rx-desc=${CMD53_RX_DESC_BYTES:-0} buildroot-jlevel=${BUILDROOT_JLEVEL:-auto} c68=${c68_profile} top=${c68_top_profile} stress=${c68_stress_profile} l3=${C68_L3_SMOKE:-0} tsens-linux=${TSENS_LINUX:-0} tsens-oracle=${TSENS_ORACLE:-0}${lab_tools_identity}${pstore_identity}"

set_config_value() {
	local config=$1 key=$2 value=$3
	python3 - "$config" "$key" "$value" <<'PY'
from pathlib import Path
import sys

config, key, value = sys.argv[1:]
path = Path(config)
lines = path.read_text(encoding="utf-8").splitlines()
prefixes = (f"{key}=", f"# {key} is not set")
replacement = value if value.startswith("# ") else f"{key}={value}"
out = []
inserted = False
for line in lines:
    if line.startswith(prefixes):
        if not inserted:
            out.append(replacement)
            inserted = True
        continue
    out.append(line)
if not inserted:
    out.append(replacement)
path.write_text("\n".join(out) + "\n", encoding="utf-8")
PY
}

contains_c68dead() {
	local path=$1
	python3 - "$path" <<'PY'
from pathlib import Path
import sys
data = Path(sys.argv[1]).read_bytes()
raise SystemExit(0 if b"C68DEAD" in data else 1)
PY
}

contains_binary_text() {
	local path=$1 marker=$2
	python3 - "$path" "$marker" <<'PY'
from pathlib import Path
import sys

path, marker = sys.argv[1:]
raise SystemExit(0 if marker.encode() in Path(path).read_bytes() else 1)
PY
}

wdt_inject_fail_closed_after_linux() {
	[[ "${CMD53_RETENTION_BB:-0}" == "1" ]] || return 0
	[[ "${BOARD_WDT_INJECT:-1}" == "1" ]] || {
		echo "CMD53_BB_WARN: skipping 0059 inject gate (BOARD_WDT_INJECT=0)" >&2
		return 0
	}
	local source="${br_output}/build/linux-custom/drivers/watchdog/esp32p4_wdt.c"
	local vmlinux="${br_output}/build/linux-custom/vmlinux"
	[[ -f "$source" && -f "$vmlinux" ]] || {
		echo "WDT_INJECT_GATE_FAIL: missing $source or $vmlinux" >&2
		exit 1
	}
	contains_binary_text "$source" 'wdt_inject_spin' || {
		echo "WDT_INJECT_GATE_FAIL: wdt_inject_spin missing from source" >&2
		exit 1
	}
	contains_binary_text "$source" 'local_irq_disable();' || {
		echo "WDT_INJECT_GATE_FAIL: local_irq_disable missing from inject source" >&2
		exit 1
	}
	contains_binary_text "$vmlinux" 'BOARD_WDT INJECT' || {
		echo "WDT_INJECT_GATE_FAIL: INJECT banner missing from vmlinux" >&2
		exit 1
	}
}

wdt_crash_fail_closed_after_linux() {
	[[ "${CMD53_RETENTION_BB:-0}" == "1" ]] || return 0
	if [[ "${BOARD_WDT_CRASH_CAPSULE:-1}" != "1" ]]; then
		echo "CMD53_BB_WARN: skipping 0054 fail-closed gate (BOARD_WDT_CRASH_CAPSULE=0)" >&2
		return 0
	fi

	local patch="${patch_stage}/0054-wdt-crash-capsule.patch"
	local source="${br_output}/build/linux-custom/drivers/watchdog/esp32p4_wdt.c"
	local vmlinux="${br_output}/build/linux-custom/vmlinux"
	local image="${br_output}/images/Image"
	local attest="${output}/wdt-crash-capsule-attestation.json"
	local expected_patch_sha="${CMD53_BB_0054_SHA256:-}"
	local expected_bb_pa="${CMD53_BB_PA:-}"
	local nm="${br_output}/host/bin/riscv32-buildroot-linux-uclibc-nm"
	local objdump="${br_output}/host/bin/riscv32-buildroot-linux-uclibc-objdump"

	for required in "$patch" "$source" "$vmlinux" "$image"; do
		[[ -f "$required" ]] || {
			echo "WDT_CAPSULE_GATE_FAIL: missing ${required}" >&2
			exit 1
		}
	done
	[[ "$expected_patch_sha" =~ ^[[:xdigit:]]{64}$ ]] || {
		echo "WDT_CAPSULE_GATE_FAIL: missing or malformed rendered 0054 SHA256" >&2
		exit 1
	}
	[[ -n "$expected_bb_pa" ]] || {
		echo "WDT_CAPSULE_GATE_FAIL: missing CMD53 retention PA" >&2
		exit 1
	}
	[[ -x "$nm" && -x "$objdump" ]] || {
		echo "WDT_CAPSULE_GATE_FAIL: cross nm/objdump is missing" >&2
		exit 1
	}

	# The source gate below asserts that capture_crash, the
	# PRETIMEOUT pr_emerg and dump_stack() are all PRESENT.  Presence was
	# never the problem.  The 2026-08-28 S0 shot lost its capsule because the
	# print came FIRST and the handler had only 1.000 s before the stage-1
	# reset, so an empty capsule could not distinguish an IRQ-off hard lock
	# from a printk/console deadlock.  ORDER is the invariant and nothing
	# checked it (CLAUDE.md 14.2).  Assert it separately, with the required
	# grace cap stated HERE on the requirement side rather than read back out
	# of the artifact under test (CLAUDE.md 14.16).
	#
	# required_grace_cap is in MWDT ticks of 1 ms.  30000 puts the stage-0
	# pretimeout IRQ 30.000 s ahead of the stage-1 reset, so the handler is no
	# longer racing a 1.000 s window while it writes a capsule and, in the
	# diagnostic image, a dump_stack() to a 115200-baud console.  The stage-1
	# reset deadline itself is unchanged.
	local required_grace_cap=30000
	python3 "${firmware_root}/linux/cmd53-bb/assert_pretimeout_order.py" \
		--source "$source" \
		--stacktrace "$stacktrace_diagnostics" \
		--expect-grace-cap "$required_grace_cap" || {
		echo "WDT_CAPSULE_GATE_FAIL: pretimeout capsule-before-print ordering or grace cap assertion failed" >&2
		exit 1
	}

	python3 - "$patch" "$source" "$vmlinux" "$image" "$attest" \
		"$expected_patch_sha" "$expected_bb_pa" "$nm" "$objdump" <<'PY'
import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path

(
    patch_path,
    source_path,
    vmlinux_path,
    image_path,
    attest_path,
    expected_patch_sha,
    expected_bb_pa,
    nm_path,
    objdump_path,
) = sys.argv[1:]


def sha256(path: str) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def fail(message: str) -> "NoReturn":
    raise SystemExit(f"WDT_CAPSULE_GATE_FAIL: {message}")


actual_patch_sha = sha256(patch_path)
if actual_patch_sha.lower() != expected_patch_sha.lower():
    fail(
        "rendered 0054 SHA mismatch "
        f"(expected {expected_patch_sha}, got {actual_patch_sha})"
    )

source = Path(source_path).read_text(encoding="utf-8", errors="replace")
required_source = (
    "CRASH_CAPSULE_MAGIC",
    "TIMG_WDT_STG1",
    "FIELD_PREP(TIMG_WDT_STG0, TIMG_WDT_STG_SEL_INT)",
    "FIELD_PREP(TIMG_WDT_STG1, TIMG_WDT_STG_SEL_RESET_SYSTEM)",
    "writel(pretimeout_ticks, wdt->base + TIMG_WDTCONFIG2)",
    "writel(timeout_ticks, wdt->base + TIMG_WDTCONFIG3)",
    "writel(int_ena | TIMG_WDT_INT, wdt->base + TIMG_INT_ENA_TIMERS)",
    "writel(int_ena & ~TIMG_WDT_INT, wdt->base + TIMG_INT_ENA_TIMERS)",
    "devm_request_irq(dev, wdt->irq, esp32p4_wdt_pretimeout",
    "capture_crash",
    "module_param_named(test_no_feed",
    "if (wdt_test_no_feed)",
    'pr_emerg("BOARD_WDT PRETIMEOUT',
    'pr_emerg("BOARD_WDT CAPSULE_COMMIT',
)
if os.environ.get("STACKTRACE_DIAGNOSTICS", "0") == "1":
    required_source += ("dump_stack();",)
missing_source = [marker for marker in required_source if marker not in source]
if missing_source:
    fail("source implementation markers missing: " + ", ".join(missing_source))
if "Stages 1-3 stay OFF" in source:
    fail("old stage-0-only watchdog implementation remains in source")
if expected_bb_pa not in source:
    fail("rendered CMD53 retention PA is absent from the built source")

nm = subprocess.run(
    [nm_path, "--defined-only", "-n", vmlinux_path],
    check=False,
    capture_output=True,
    text=True,
)
if nm.returncode:
    fail(f"nm failed with exit {nm.returncode}")
symbol_names = (
    "esp32p4_wdt_arm",
    "esp32p4_wdt_pretimeout",
    "capture_crash",
)
nm_lines = nm.stdout.splitlines()
missing_symbols = [
    name
    for name in symbol_names
    if not any(line.split() and line.split()[-1] == name for line in nm_lines)
]
if missing_symbols:
    fail("vmlinux symbols missing: " + ", ".join(missing_symbols))

disassembly = {}
for name in symbol_names:
    result = subprocess.run(
        [objdump_path, "-d", f"--disassemble={name}", vmlinux_path],
        check=False,
        capture_output=True,
        text=True,
    )
    if result.returncode or f"<{name}>:" not in result.stdout:
        fail(f"vmlinux disassembly missing {name}")
    disassembly[name] = True

payload = {
    "schema": 1,
    "kind": "wdt-crash-capsule-build-attestation",
    "patch": {
        "path": patch_path,
        "sha256": actual_patch_sha,
    },
    "source": {
        "path": source_path,
        "sha256": sha256(source_path),
        "markers": list(required_source),
    },
    "vmlinux": {
        "path": vmlinux_path,
        "sha256": sha256(vmlinux_path),
        "symbols": list(symbol_names),
        "disassembly": disassembly,
    },
    "Image": {
        "path": image_path,
        "sha256": sha256(image_path),
    },
    "cmd53_retention_pa": expected_bb_pa,
}
Path(attest_path).write_text(
    json.dumps(payload, indent=2) + "\n",
    encoding="utf-8",
)
PY
	echo "WDT crash-capsule fail-closed gate passed: ${attest}"
}

c68_fail_closed_after_linux() {
	local kernel_config="${br_output}/build/linux-custom/.config"
	local image="${br_output}/images/Image"
	local dtb="${br_output}/images/${dts_base}.dtb"
	local vmlinux="${br_output}/build/linux-custom/vmlinux"
	local dtc="${br_output}/host/bin/dtc"
	[[ -f "$kernel_config" ]] || {
		echo "C68_GATE_FAIL: missing $kernel_config" >&2
		exit 1
	}
	if $lab_profile; then
		for expected in \
			"CONFIG_INOTIFY_USER=y" \
			"CONFIG_NET=y" \
			"CONFIG_SYSFS=y" \
			"CONFIG_USB_GADGET=y" \
			"CONFIG_USB_F_MASS_STORAGE=m" \
			"CONFIG_USB_MASS_STORAGE=m" \
			"CONFIG_BLK_DEV_LOOP=y" \
			"CONFIG_VFAT_FS=y"; do
			grep -Fqx -- "$expected" "$kernel_config" || {
				echo "M3_LAB_GATE_FAIL: kernel .config missing ${expected}" >&2
				exit 1
			}
		done
	fi
	if $c68_profile; then
		for expected in \
			"CONFIG_SMP=y" \
			"CONFIG_NR_CPUS=2" \
			"CONFIG_RISCV_BOOT_SPINWAIT=y" \
			"CONFIG_ESP32P4_IPI=y"; do
			grep -Fqx -- "${expected}" "$kernel_config" || {
				echo "C68_GATE_FAIL: kernel .config missing ${expected}" >&2
				exit 1
			}
		done
		[[ -f "$image" && -f "$dtb" && -f "$vmlinux" ]] || {
			echo "C68_GATE_FAIL: missing Image/DTB/vmlinux" >&2
			exit 1
		}
		if $c68_top_profile; then
			grep -Fqx -- "CONFIG_SERIAL_ESP32_ACM=y" "$kernel_config" || {
				echo "C68_GATE_FAIL: top/stress profile has no ttyGS1 ACM console" >&2
				exit 1
			}
		fi
		if [[ "${TSENS_LINUX:-0}" == "1" ]]; then
			for expected in \
				"CONFIG_THERMAL=y" \
				"CONFIG_THERMAL_OF=y" \
				"CONFIG_ESP32P4_TSENS=y"; do
				grep -Fqx -- "${expected}" "$kernel_config" || {
					echo "C68_GATE_FAIL: TSENS Linux build missing ${expected}" >&2
					exit 1
				}
			done
			grep -Fq 'REGI2C DAC readback' \
				"${patch_stage}/0050-thermal-esp32p4-add-lp-tsens-driver.patch" || {
				echo "C68_GATE_FAIL: TSENS patch has no REGI2C readback gate" >&2
				exit 1
			}
		fi
		[[ -x "$dtc" ]] || dtc=$(command -v dtc || true)
		[[ -n "$dtc" && -x "$dtc" ]] || {
			echo "C68_GATE_FAIL: dtc missing for DTB decompile" >&2
			exit 1
		}
		# Decompile once: `dtc | grep -q` races under pipefail (grep -q
		# exits on an early match and dtc dies on SIGPIPE).
		dtb_dts=$("$dtc" -I dtb -O dts "$dtb")
		grep -q 'cpu@1' <<<"$dtb_dts" || {
			echo "C68_GATE_FAIL: decompiled DTB has no cpu@1" >&2
			exit 1
		}
		grep -q 'interrupt-controller' <<<"$dtb_dts" || {
			echo "C68_GATE_FAIL: decompiled DTB has no interrupt-controller" >&2
			exit 1
		}
		grep -q 'espressif,esp32p4-ipi' <<<"$dtb_dts" || {
			echo "C68_GATE_FAIL: decompiled DTB has no ESP32-P4 IPI provider" >&2
			exit 1
		}
		grep -A 10 'timer@500e2000' <<<"$dtb_dts" | grep -Fq '0x17 0x36' || {
			echo "C68_GATE_FAIL: decompiled DTB has no CPU1 SYSTIMER route" >&2
			exit 1
		}
		if [[ "${TSENS_LINUX:-0}" == "1" ]]; then
			grep -Fq 'espressif,esp32p4-tsens' <<<"$dtb_dts" || {
				echo "C68_GATE_FAIL: decompiled DTB has no ESP32-P4 TSENS node" >&2
				exit 1
			}
		fi
		if [[ "${C68_L3_SMOKE:-0}" == "1" ]]; then
			[[ -x "${br_output}/target/usr/sbin/m5stamp-smp-smoke" ]] || {
				echo "C68_GATE_FAIL: L3 smoke helper is missing from target rootfs" >&2
				exit 1
			}
			contains_binary_text "$vmlinux" "m5stamp_smp_smoke" || {
				echo "C68_GATE_FAIL: L3 smoke endpoint is not present in the built kernel" >&2
				exit 1
			}
			for smoke_helper in "${br_output}/target/usr/sbin/"*smp-smoke; do
				[[ -e "$smoke_helper" ]] || continue
				[[ "$(basename "$smoke_helper")" == "m5stamp-smp-smoke" ]] || {
					echo "C68_GATE_FAIL: stale non-M5Stamp SMP smoke helper in target rootfs: $(basename "$smoke_helper")" >&2
					exit 1
				}
			done
		fi
		if $c68_stress_profile && [[ "${LINUX_ONLY:-0}" != "1" ]]; then
			[[ -x "${br_output}/target/usr/sbin/m5stamp-smp-stress" ]] || {
				echo "C68_GATE_FAIL: SMP stress helper is missing from target rootfs" >&2
				exit 1
			}
		fi
		local ipi_driver_patch="${patch_stage}/0041-esp32p4-ipi-driver.patch"
		grep -Fq 'riscv_ipi_set_virq_range' "$ipi_driver_patch" || {
			echo "C68_GATE_FAIL: staged IPI provider does not publish virq range" >&2
			exit 1
		}
		grep -Fq 'CPUHP_AP_IRQ_ESP32P4_IPI_STARTING' "$ipi_driver_patch" || {
			echo "C68_GATE_FAIL: staged IPI provider has no CPU-start ordering hook" >&2
			exit 1
		}
		local timer_patch="${patch_stage}/0042-esp32p4-systimer-cpu1.patch"
		grep -Fq 'CPUHP_AP_IRQ_ESP32P4_TIMER_STARTING' "$timer_patch" || {
			echo "C68_GATE_FAIL: staged SYSTIMER patch has no CPU-start timer hook" >&2
			exit 1
		}
		grep -Fq 'ST_TARGET0_HI + 0x08' "$timer_patch" || {
			echo "C68_GATE_FAIL: staged SYSTIMER patch has no target1 comparator" >&2
			exit 1
		}
		grep -Fq 'writel(1, st_base + st_comp_load[cpu]);' "$timer_patch" || {
			echo "C68_GATE_FAIL: staged SYSTIMER patch has wrong COMPx_LOAD trigger" >&2
			exit 1
		}
		if grep -Fq 'writel(bit, st_base + st_comp_load[cpu]);' "$timer_patch"; then
			echo "C68_GATE_FAIL: staged SYSTIMER patch uses target mask for COMPx_LOAD" >&2
			exit 1
		fi
		local timer_lock_patch="${patch_stage}/0045-esp32p4-systimer-st-conf-lock.patch"
		if [[ "${C68_TIMER_LOCK:-0}" == "1" ]]; then
			grep -Fq 'DEFINE_RAW_SPINLOCK(st_lock)' "$timer_lock_patch" || {
				echo "C68_GATE_FAIL: staged SYSTIMER lock patch has no shared-register lock" >&2
				exit 1
			}
			grep -Fq 'raw_spin_lock_irqsave(&st_lock, flags)' "$timer_lock_patch" || {
				echo "C68_GATE_FAIL: staged SYSTIMER lock patch does not serialize re-arm" >&2
				exit 1
			}
		fi
		local timer_observe_patch="${patch_stage}/0044-esp32p4-systimer-observe-cpu1.patch"
		if [[ "${C68_TIMER_OBSERVE:-0}" == "1" ]]; then
			grep -Fq 'OBS cpu1-set-next' "$timer_observe_patch" || {
				echo "C68_GATE_FAIL: timer observe patch has no CPU1 set_next snapshot" >&2
				exit 1
			}
			grep -Fq 'OBS cpu1-timer-irq' "$timer_observe_patch" || {
				echo "C68_GATE_FAIL: timer observe patch has no CPU1 ISR snapshot" >&2
				exit 1
			}
			grep -Fq 'OBS timer-map' "$timer_observe_patch" || {
				echo "C68_GATE_FAIL: timer observe patch has no INTMTX snapshot" >&2
				exit 1
			}
			grep -Fq 'OBS timer-unmask' "$timer_observe_patch" || {
				echo "C68_GATE_FAIL: timer observe patch has no CPU1 CLIC snapshot" >&2
				exit 1
			}
			grep -Fq 'OBS timer-clic-local' "$timer_observe_patch" || {
				echo "C68_GATE_FAIL: timer observe patch has no CPU1 local CLIC readback" >&2
				exit 1
			}
			grep -Fq 'CLIC_LOCAL_OFF=0x5c' "$timer_observe_patch" || {
				echo "C68_GATE_FAIL: timer observe patch has no CLIC slot-23 offset" >&2
				exit 1
			}
			grep -Fq 'INTMTX1_OFF=0xd8' "$timer_observe_patch" || {
				echo "C68_GATE_FAIL: timer observe patch has no CORE1 INTMTX offset" >&2
				exit 1
			}
			grep -Fq 'OBS cpu1-timer-counts' "$timer_observe_patch" || {
				echo "C68_GATE_FAIL: timer observe patch has no arm/irq/event/rearm ledger" >&2
				exit 1
			}
			grep -Fq 'timer_rearm_count' "$timer_observe_patch" || {
				echo "C68_GATE_FAIL: timer observe patch has no rearm counter" >&2
				exit 1
			}
			grep -Fq 'actual_cpu=%u' "$timer_observe_patch" || {
				echo "C68_GATE_FAIL: timer observe patch has no ISR CPU identity" >&2
				exit 1
			}
			grep -Fq 'OBS cpu1-timer-post-event' "$timer_observe_patch" || {
				echo "C68_GATE_FAIL: timer observe patch has no post-event snapshot" >&2
				exit 1
			}
		fi
		local context_observe_patch="${patch_stage}/0046-esp32p4-cpu1-context-observe.patch"
		if [[ "${C68_CONTEXT_OBSERVE:-0}" == "1" ]]; then
			grep -Fq 'OBS cpu1-context' "$context_observe_patch" || {
				echo "C68_GATE_FAIL: CPU1 context observe patch has no switch trace" >&2
				exit 1
			}
			grep -Fq 'OBS cpu1-illegal' "$context_observe_patch" || {
				echo "C68_GATE_FAIL: CPU1 context observe patch has no illegal-trap trace" >&2
				exit 1
			}
		fi
		local illegal_observe_patch="${patch_stage}/0047-esp32p4-cpu1-illegal-observe.patch"
		if [[ "${C68_ILLEGAL_OBSERVE:-0}" == "1" ]]; then
			grep -Fq 'OBS cpu1-illegal' "$illegal_observe_patch" || {
				echo "C68_GATE_FAIL: CPU1 illegal observe patch has no trap trace" >&2
				exit 1
			}
		fi
		local l3_smoke_patch="${patch_stage}/0048-esp32p4-l3-smoke-endpoint.patch"
		local l3_workqueue_patch="${patch_stage}/0049-esp32p4-l3-smoke-workqueue.patch"
		if [[ "${C68_L3_SMOKE:-0}" == "1" ]]; then
			grep -Fq '/proc/m5stamp_smp_smoke' "$l3_smoke_patch" || {
				echo "C68_GATE_FAIL: L3 smoke patch has no proc endpoint" >&2
				exit 1
			}
			grep -Fq 'smp_call_function_single' "$l3_smoke_patch" || {
				echo "C68_GATE_FAIL: L3 smoke patch has no cross-call exercise" >&2
				exit 1
			}
			grep -Fq 'schedule_work_on(1' "$l3_workqueue_patch" || {
				echo "C68_GATE_FAIL: L3 reverse call is not deferred from IPI context" >&2
				exit 1
			}
			grep -Fq 'generation++' "$l3_workqueue_patch" || {
				echo "C68_GATE_FAIL: L3 reverse work has no generation advance" >&2
				exit 1
			}
			grep -Fq 'reverse_work_generation' "$l3_workqueue_patch" || {
				echo "C68_GATE_FAIL: L3 reverse work has no generation guard" >&2
				exit 1
			}
			grep -Fq 'work_pending(&result->reverse_work)' "$l3_workqueue_patch" || {
				echo "C68_GATE_FAIL: L3 reverse work has no stale-work assertion" >&2
				exit 1
			}
			grep -Fq 'cancel_work_sync' "$l3_workqueue_patch" || {
				echo "C68_GATE_FAIL: L3 reverse work has no completion cleanup" >&2
				exit 1
			}
		fi
		grep -Fq '<&clic0 23 54 IRQ_TYPE_LEVEL_HIGH>' \
			"${dts_stage}/espressif/${dts_base}.dts" || {
			echo "C68_GATE_FAIL: staged DTS has no CPU1 SYSTIMER target1 route" >&2
			exit 1
		}
		python3 - "$ipi_driver_patch" \
			"${br_output}/build/linux-custom/arch/riscv/kernel/smpboot.c" <<'PY'
from pathlib import Path
import sys

provider = Path(sys.argv[1]).read_text(encoding="utf-8")
smpboot = Path(sys.argv[2]).read_text(encoding="utf-8")
if provider.rindex("riscv_ipi_set_virq_range(") < provider.index("ret = cpuhp_setup_state"):
    raise SystemExit("C68_GATE_FAIL: virq range is published before CPUHP hook")
if smpboot.index("notify_cpu_starting") > smpboot.index("riscv_ipi_enable"):
    raise SystemExit("C68_GATE_FAIL: CPU1 smpboot enables IPI before CPUHP notification")
PY
		local f
		for f in \
			"${patch_stage}/0038-c68-clean-release-spinwait.patch" \
			"${patch_stage}/0039-c68-clean-release-smpboot.patch" \
			"${patch_stage}/0040-esp32p4-ipi-provider.patch" \
			"${patch_stage}/0041-esp32p4-ipi-driver.patch" \
			"${patch_stage}/0042-esp32p4-systimer-cpu1.patch" \
			"${patch_stage}/0049-esp32p4-l3-smoke-workqueue.patch" \
			"$vmlinux" "$image"; do
			[[ -f "$f" ]] || continue
			if contains_c68dead "$f"; then
				echo "C68_GATE_FAIL: C68DEAD remains in $f" >&2
				exit 1
			fi
		done
		if [[ -f "$timer_observe_patch" ]]; then
			if contains_c68dead "$timer_observe_patch"; then
				echo "C68_GATE_FAIL: C68DEAD remains in timer observe patch" >&2
				exit 1
			fi
		fi
		if [[ -f "$timer_lock_patch" ]]; then
			if contains_c68dead "$timer_lock_patch"; then
				echo "C68_GATE_FAIL: C68DEAD remains in timer lock patch" >&2
				exit 1
			fi
		fi
		if [[ -f "$context_observe_patch" ]]; then
			if contains_c68dead "$context_observe_patch"; then
				echo "C68_GATE_FAIL: C68DEAD remains in CPU1 context observe patch" >&2
				exit 1
			fi
		fi
		if [[ -f "$illegal_observe_patch" ]]; then
			if contains_c68dead "$illegal_observe_patch"; then
				echo "C68_GATE_FAIL: C68DEAD remains in CPU1 illegal observe patch" >&2
				exit 1
			fi
		fi
		if [[ -f "$l3_smoke_patch" ]]; then
			if contains_c68dead "$l3_smoke_patch"; then
				echo "C68_GATE_FAIL: C68DEAD remains in L3 smoke patch" >&2
				exit 1
			fi
		fi
		local manifest_in="${output}/c68-manifest.in.json"
		local timer_lock_manifest=""
		if [[ -f "$timer_lock_patch" ]]; then
			timer_lock_manifest="$timer_lock_patch"
		fi
		local timer_observe_manifest=""
		if [[ -f "$timer_observe_patch" ]]; then
			timer_observe_manifest="$timer_observe_patch"
		fi
		local context_observe_manifest=""
		if [[ -f "$context_observe_patch" ]]; then
			context_observe_manifest="$context_observe_patch"
		fi
		local illegal_observe_manifest=""
		if [[ -f "$illegal_observe_patch" ]]; then
			illegal_observe_manifest="$illegal_observe_patch"
		fi
		local l3_smoke_manifest=""
		if [[ -f "$l3_smoke_patch" ]]; then
			l3_smoke_manifest="$l3_smoke_patch"
		fi
		local tsens_linux_manifest=""
		if [[ "${TSENS_LINUX:-0}" == "1" &&
			-f "${patch_stage}/0050-thermal-esp32p4-add-lp-tsens-driver.patch" ]]; then
			tsens_linux_manifest="${patch_stage}/0050-thermal-esp32p4-add-lp-tsens-driver.patch"
		fi
		python3 - "$manifest_in" "$kernel_config" "$image" "$dtb" "$vmlinux" \
			"${C68_BOOT_SHIM_BIN:-}" "${C68_BOOT_SHIM_ELF:-}" \
			"${patch_stage}/0038-c68-clean-release-spinwait.patch" \
			"${patch_stage}/0039-c68-clean-release-smpboot.patch" \
			"${patch_stage}/0040-esp32p4-ipi-provider.patch" \
			"${patch_stage}/0041-esp32p4-ipi-driver.patch" \
			"${patch_stage}/0042-esp32p4-systimer-cpu1.patch" \
			"$timer_lock_manifest" \
			"$context_observe_manifest" \
			"$illegal_observe_manifest" \
			"$timer_observe_manifest" \
			"$l3_smoke_manifest" \
			"$tsens_linux_manifest" \
			"${dts_stage}/espressif/${dts_base}.dts" \
			"${kernel_config_fragment}" <<'PY'
import json, os, sys
from pathlib import Path
out, kcfg, image, dtb, vmlinux, shim_bin, shim_elf, p38, p39, p40, p41, p42, p45, p46, p47, p44, p48, p50, dts, frag = sys.argv[1:]
files = {
    "kernel_config": kcfg,
    "Image": image,
    "dtb": dtb,
    "vmlinux": vmlinux,
    "patch_0038_staged": p38,
    "patch_0039_staged": p39,
    "patch_0040_staged": p40,
    "patch_0041_staged": p41,
    "patch_0042_staged": p42,
    "staged_dts": dts,
    "kernel_config_fragment": frag,
}
if p45:
    files["patch_0045_staged"] = p45
if p46:
    files["patch_0046_staged"] = p46
if p47:
    files["patch_0047_staged"] = p47
if p44:
    files["patch_0044_staged"] = p44
if p48:
    files["patch_0048_staged"] = p48
if p50:
    files["patch_0050_staged"] = p50
if shim_bin:
    files["boot_shim_bin"] = shim_bin
if shim_elf:
    files["boot_shim_elf"] = shim_elf
payload = {
    "profile": "c68-clean-release",
    "release_pa": os.environ.get("C68_RELEASE_PA", ""),
    "stage_pa": os.environ.get("C68_STAGE_PA", ""),
    "entry_pa": os.environ.get("C68_ENTRY_PA", ""),
    "files": files,
    "kernel_config_digest_note": "sha256 recorded by write_manifest.py",
}
Path(out).write_text(json.dumps(payload), encoding="utf-8")
PY
		python3 "${firmware_root}/linux/c68/write_manifest.py" \
			"${output}/c68-manifest.json" "$manifest_in"
		echo "C68 fail-closed gates passed: ${output}/c68-manifest.json"
	else
		if grep -Fqx -- "CONFIG_SMP=y" "$kernel_config"; then
			echo "UP kernel config gate failed: CONFIG_SMP=y without C68 profile" >&2
			exit 1
		fi
	fi
}

profile_fail_closed_after_rootfs() {
	local config="${br_output}/.config"
	local target="${br_output}/target"

	if $network_profile; then
		if ! $lab_profile; then
			if ! grep -Fqx -- "BR2_PACKAGE_NETWORK_MINIMAL=y" "$config" ||
				[[ ! -x "${target}/etc/init.d/S40network" ]] ||
				[[ -L "${target}/etc/init.d/S40network" ]] ||
				[[ "$(head -c 4 "${target}/etc/init.d/S40network")" != bFLT ]]; then
				echo "profile gate failed: native M2/M3 S40network missing" >&2
				exit 1
			fi
		fi
		grep -Fqx -- "BR2_PACKAGE_ESP_HOSTED_NG=y" "$config" || {
			echo "profile gate failed: network profile has no ESP-Hosted package" >&2
			exit 1
		}
	else
		for expected in \
			"# BR2_PACKAGE_ESP_HOSTED_NG is not set" \
			"# BR2_PACKAGE_IW is not set"; do
			grep -Fqx -- "$expected" "$config" || {
				echo "profile gate failed: non-network profile has ${expected}" >&2
				exit 1
			}
		done
		for stale in \
			"${target}/etc/init.d/S01seedrng" \
			"${target}/etc/init.d/S40network" \
			"${target}/etc/init.d/S41timesync" \
			"${target}/usr/sbin/sdio-diag"; do
			[[ ! -e "$stale" ]] || {
				echo "profile gate failed: non-network rootfs contains ${stale}" >&2
				exit 1
			}
		done
	fi

	if $ssh_profile; then
		grep -Fqx -- "BR2_PACKAGE_DROPBEAR=y" "$config" || {
			echo "profile gate failed: SSH profile has no Dropbear config" >&2
			exit 1
		}
		if $lab_profile; then
			if [[ "$(readlink "${target}/usr/sbin/sysinfo")" != ../lib/board/sysinfo ]]; then
				echo "m3-lab rootfs check failed: sysinfo does not point to the board binary" >&2
				exit 1
			fi
			if [[ "$(readlink "${target}/etc/init.d/S05tmpfs")" != ../../usr/lib/board/s05tmpfs ]]; then
				echo "m3-lab rootfs check failed: S05tmpfs does not point to s05tmpfs" >&2
				exit 1
			fi
			if [[ "$(readlink "${target}/etc/init.d/S40network")" != ../../usr/lib/board/network-init ]]; then
				echo "m3-lab rootfs check failed: S40network does not point to network-init" >&2
				exit 1
			fi
			for required in "${target}/usr/lib/board/network-init" "${target}/usr/lib/board/c6-recover" \
				"${target}/usr/lib/board/lease-apply" "${target}/usr/bin/m5sh" \
				"${target}/usr/bin/m5-config" "${target}/usr/lib/board/m5-config-write" \
				"${target}/usr/lib/board/m5-config-menu" "${target}/usr/lib/board/s05tmpfs" \
				"${target}/usr/sbin/sysinfo"; do
				if [[ ! -x "$required" || "$(head -c 4 "$required")" != bFLT ]]; then
					echo "m3-lab rootfs check failed: missing native executable: ${required}" >&2
					exit 1
				fi
			done
			for required in \
				"${target}/etc/init.d/S45bootsync" \
				"${target}/usr/sbin/bootsyncd" \
				"${target}/usr/sbin/console-wait" \
				"${target}/usr/sbin/usb-lun" \
				"${target}/usr/sbin/update-status"; do
				[[ -x "$required" ]] || {
					echo "m3-lab rootfs check failed: required executable missing or not executable: ${required}" >&2
					exit 1
				}
			done
		fi
	else
		expected="# BR2_PACKAGE_DROPBEAR is not set"
		grep -Fqx -- "$expected" "$config" || {
			echo "profile gate failed: non-SSH profile has ${expected}" >&2
			exit 1
		}
		for stale in \
			"${target}/etc/init.d/S50dropbear" \
			"${target}/etc/init.d/S85ssh" \
			"${target}/usr/sbin/dropbear" \
			"${target}/usr/bin/dropbear" \
			"${target}/etc/dropbear"; do
			[[ ! -e "$stale" ]] || {
				echo "profile gate failed: non-SSH rootfs contains ${stale}" >&2
				exit 1
			}
		done
	fi

	if [[ "${C68_L3_SMOKE:-0}" == "1" ]]; then
		grep -Fqx -- "BR2_PACKAGE_M5STAMP_SMP_SMOKE=y" "$config" || {
			echo "profile gate failed: L3 profile has no M5Stamp smoke package" >&2
			exit 1
		}
	else
		grep -Fqx -- "# BR2_PACKAGE_M5STAMP_SMP_SMOKE is not set" "$config" || {
			echo "profile gate failed: non-L3 profile has M5Stamp smoke package" >&2
			exit 1
		}
		[[ ! -e "${target}/usr/sbin/m5stamp-smp-smoke" ]] || {
			echo "profile gate failed: non-L3 rootfs contains M5Stamp smoke helper" >&2
			exit 1
		}
	fi
	if $c68_stress_profile; then
		grep -Fqx -- "BR2_PACKAGE_M5STAMP_SMP_STRESS=y" "$config" || {
			echo "profile gate failed: stress profile has no M5Stamp stress package" >&2
			exit 1
		}
	else
		grep -Fqx -- "# BR2_PACKAGE_M5STAMP_SMP_STRESS is not set" "$config" || {
			echo "profile gate failed: non-stress profile has M5Stamp stress package" >&2
			exit 1
		}
		[[ ! -e "${target}/usr/sbin/m5stamp-smp-stress" ]] || {
			echo "profile gate failed: non-stress rootfs contains M5Stamp stress helper" >&2
			exit 1
		}
	fi
	if [[ "$stacktrace_diagnostics" == "1" ]]; then
		local rootfs_image="${br_output}/images/rootfs.squashfs"
		[[ -s "$rootfs_image" ]] || {
			echo "stacktrace diagnostic gate failed: rootfs image missing" >&2
			exit 1
		}
		local rootfs_bytes
		rootfs_bytes=$(stat -c '%s' "$rootfs_image")
		# physmap-core maps the mtd-rom resource at its exact reg size
		# (0092); the window is the 7 MiB rootfs partition, so a
		# SquashFS larger than that cannot be mounted.
		(( rootfs_bytes <= 0x700000 )) || {
			echo "stacktrace diagnostic gate failed: rootfs=${rootfs_bytes} exceeds 7 MiB physmap window" >&2
			exit 1
		}
		echo "Stacktrace diagnostic rootfs window gate passed: ${rootfs_bytes} bytes"
	fi
}

if $print_only; then
	echo "${profile^^} preflight passed; would run:"
	printf '  make'; printf ' %q' "${make_args[@]}"; echo " ${br_defconfig}"
	printf '  make'; printf ' %q' "${make_args[@]}"; echo " olddefconfig"
	printf '  make'; printf ' %q' "${make_args[@]}"; echo " all"
	exit 0
fi

# The locked Linux checkout is intentionally shallow, so use a deterministic
# source archive rather than asking Buildroot's Git backend to traverse a
# missing parent history or to download the same kernel again.  The archive is
# generated outside Git and is reused by subsequent incremental builds.
if [[ ! -s "$linux_tarball" ]]; then
	linux_epoch=$(git -C "$linux_root" log -1 --format=%ct)
	linux_archive_dir="linux-${linux_commit}"
	linux_tarball_tmp="${linux_tarball}.tmp.$$"
	tar --sort=name --mtime="@${linux_epoch}" --owner=0 --group=0 --numeric-owner \
		--mode='go=u,go-w' --exclude='./.git' \
		--transform="s#^\./#${linux_archive_dir}/#" \
		-C "$linux_root" -czf "$linux_tarball_tmp" .
	mv -f -- "$linux_tarball_tmp" "$linux_tarball"
fi

if [[ "${CMD53_BB_SKIP_BR_CLEAN:-0}" == "1" ]]; then
	echo "CMD53_BB: skipping Buildroot clean (CMD53_BB_SKIP_BR_CLEAN=1); linux-dirclean still applies" >&2
	# Keep stamp in sync so a later non-skip rebuild still sees the real identity.
	mkdir -p -- "$(dirname -- "$profile_stamp")"
	printf '%s\n' "$profile_identity" >"$profile_stamp"
elif [[ -d "$br_output" && ! -f "$profile_stamp" &&
      ( -f "${br_output}/.config" ||
        -d "${br_output}/target" ||
        -d "${br_output}/build" ) ]]; then
	echo "Buildroot output has no profile stamp; cleaning ${br_output}" >&2
	make "${make_args[@]}" clean
fi
if [[ "${CMD53_BB_SKIP_BR_CLEAN:-0}" != "1" && -f "$profile_stamp" ]]; then
	previous_profile=""
	previous_profile=$(<"$profile_stamp")
	if [[ "$previous_profile" != "$profile_identity" ]]; then
		echo "Buildroot profile changed; cleaning ${br_output}" >&2
		make "${make_args[@]}" clean
		rm -f -- "$profile_stamp"
	fi
fi

make "${make_args[@]}" ${br_defconfig}
# Buildroot's defconfig intentionally contains the board defaults only.  Lock
# the source revision and patch staging path in the generated output so the
# repository does not duplicate a moving hash or vendor reference patches.
set_config_value "${br_output}/.config" BR2_LINUX_KERNEL_CUSTOM_VERSION "# BR2_LINUX_KERNEL_CUSTOM_VERSION is not set"
set_config_value "${br_output}/.config" BR2_LINUX_KERNEL_CUSTOM_GIT "# BR2_LINUX_KERNEL_CUSTOM_GIT is not set"
set_config_value "${br_output}/.config" BR2_LINUX_KERNEL_CUSTOM_TARBALL y
set_config_value "${br_output}/.config" BR2_LINUX_KERNEL_CUSTOM_TARBALL_LOCATION "\"file://${linux_tarball}\""
set_config_value "${br_output}/.config" BR2_LINUX_KERNEL_PATCH "\"${patch_stage}\""
set_config_value "${br_output}/.config" BR2_LINUX_KERNEL_USE_CUSTOM_CONFIG y
set_config_value "${br_output}/.config" BR2_LINUX_KERNEL_CUSTOM_CONFIG_FILE "\"${firmware_root}/linux/${kernel_config_src}\""
set_config_value "${br_output}/.config" BR2_LINUX_KERNEL_DTS_SUPPORT y
# No in-tree DTS name: the board DTB comes from the staged DTS directory
# (BR2_LINUX_KERNEL_CUSTOM_DTS_DIR and its Makefile).  main wrote an
# over-escaped name here that olddefconfig reset to "", so "" is what the
# released Stamp images were built with; a real name such as
# espressif/tab5 makes Buildroot ask for a .dtb that has no rule.
set_config_value "${br_output}/.config" BR2_LINUX_KERNEL_INTREE_DTS_NAME '""'
set_config_value "${br_output}/.config" BR2_LINUX_KERNEL_CUSTOM_DTS_PATH "# BR2_LINUX_KERNEL_CUSTOM_DTS_PATH is not set"
set_config_value "${br_output}/.config" BR2_LINUX_KERNEL_CUSTOM_DTS_DIR "\"${dts_stage}\""
set_config_value "${br_output}/.config" BR2_RISCV_USE_MMU "# BR2_RISCV_USE_MMU is not set"
set_config_value "${br_output}/.config" BR2_BINFMT_FLAT y
if $network_profile; then
	set_config_value "${br_output}/.config" BR2_PACKAGE_STAMP_P4_M2 y
	set_config_value "${br_output}/.config" BR2_PACKAGE_STAMP_P4_M1 "# BR2_PACKAGE_STAMP_P4_M1 is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_ESP_HOSTED_NG y
	set_config_value "${br_output}/.config" BR2_PACKAGE_IW y
	set_config_value "${br_output}/.config" BR2_GLOBAL_PATCH_DIR "\"${global_patch_stage}\""
else
	set_config_value "${br_output}/.config" BR2_PACKAGE_STAMP_P4_M2 "# BR2_PACKAGE_STAMP_P4_M2 is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_STAMP_P4_M1 y
	set_config_value "${br_output}/.config" BR2_PACKAGE_ESP_HOSTED_NG "# BR2_PACKAGE_ESP_HOSTED_NG is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_IW "# BR2_PACKAGE_IW is not set"
	set_config_value "${br_output}/.config" BR2_GLOBAL_PATCH_DIR "# BR2_GLOBAL_PATCH_DIR is not set"
fi
if [[ "${C68_L3_SMOKE:-0}" == "1" ]]; then
	[[ "$c68_profile" == true ]] || {
		echo "L3 smoke requires C68_CLEAN_RELEASE=1" >&2
		exit 1
	}
	[[ "${LINUX_ONLY:-0}" != "1" ]] || {
		echo "L3 smoke requires a full Buildroot build, not LINUX_ONLY=1" >&2
		exit 1
	}
	set_config_value "${br_output}/.config" BR2_PACKAGE_M5STAMP_SMP_SMOKE y
fi
if $c68_stress_profile; then
	[[ "$c68_profile" == true ]] || {
		echo "C68 stress requires C68_CLEAN_RELEASE=1" >&2
		exit 1
	}
	[[ "${C68_L3_SMOKE:-0}" == "1" ]] || {
		echo "C68 stress requires C68_L3_SMOKE=1" >&2
		exit 1
	}
	[[ "${LINUX_ONLY:-0}" != "1" ]] || {
		echo "C68 stress requires a full Buildroot build" >&2
		exit 1
	}
	set_config_value "${br_output}/.config" BR2_PACKAGE_M5STAMP_SMP_STRESS y
else
	set_config_value "${br_output}/.config" BR2_PACKAGE_M5STAMP_SMP_STRESS "# BR2_PACKAGE_M5STAMP_SMP_STRESS is not set"
fi
if [[ "${C68_L3_SMOKE:-0}" != "1" ]]; then
	set_config_value "${br_output}/.config" BR2_PACKAGE_M5STAMP_SMP_SMOKE "# BR2_PACKAGE_M5STAMP_SMP_SMOKE is not set"
fi

# Tab5 builds on the Stamp userland: the Stamp overlay (S00mounts, init
# scripts, ...) always comes first and the Tab5 overlay on top of it.
rootfs_overlay="${external_root}/board/stamp-p4/rootfs-overlay"
if [[ "$board" != stamp-p4 ]]; then
	rootfs_overlay="${rootfs_overlay} ${external_root}/${board_dir}/rootfs-overlay"
fi
post_build_scripts="${external_root}/${board_dir}/post-build.sh"
users_table="${external_root}/${board_dir}/users.txt"
busybox_fragments=""
if $network_profile; then
	# M2 loads esp32_sdio.ko from S40network.  Keep the module-loader
	# applets enabled even when no SSH profile is selected; otherwise the
	# script's deliberately swallowed `modprobe` failure leaves SDIO
	# discovery looking healthy while wlan0 can never appear.
	busybox_fragments="${external_root}/board/stamp-p4/busybox.fragment"
fi
if $ssh_profile; then
	rootfs_overlay="${rootfs_overlay} ${m3_stage}/rootfs-overlay"
	post_build_scripts="${post_build_scripts} ${m3_stage}/post-build.sh"
	users_table="${m3_stage}/users.txt"
	busybox_fragments="${m3_stage}/busybox.fragment"
	localoptions="${m3_stage}/dropbear-localoptions.h"
	if $lab_profile; then
		rootfs_overlay="${rootfs_overlay} ${lab_stage}/rootfs-overlay"
		rootfs_overlay="${rootfs_overlay} ${lab_provision_stage}"
		# The generic lab login banner describes the Stamp's USB drive
		# (credentials.txt, autorun), which the Tab5 does not have.
		if [[ "$board" == tab5 ]]; then
			rootfs_overlay="${rootfs_overlay} ${lab_stage}/rootfs-overlay-tab5"
		fi
		post_build_scripts="${post_build_scripts} ${lab_stage}/post-build.sh"
		users_table="${lab_stage}/users.txt"
		busybox_fragments="${busybox_fragments} ${lab_stage}/busybox.fragment"
		if [[ "$board" == tab5 ]]; then
			# Last fragment wins: keep the tab5 additions after the
			# shared m3-lab fragment that disables hwclock.
			busybox_fragments="${busybox_fragments} ${lab_stage}/busybox-tab5.fragment"
		fi
		localoptions="${lab_stage}/dropbear-localoptions.h"
	fi
	set_config_value "${br_output}/.config" BR2_ROOTFS_OVERLAY "\"${rootfs_overlay}\""
	set_config_value "${br_output}/.config" BR2_ROOTFS_POST_BUILD_SCRIPT "\"${post_build_scripts}\""
	set_config_value "${br_output}/.config" BR2_ROOTFS_USERS_TABLES "\"${users_table}\""
	set_config_value "${br_output}/.config" BR2_PACKAGE_DROPBEAR y
	if $lab_tools; then
		# Lab needs dbclient for loopback SSH proof and tcpdump for
		# directional ARP/ICMP/TCP/22 evidence.  Production m3 and
		# LAB_TOOLS=0 stay client-less.
		set_config_value "${br_output}/.config" BR2_PACKAGE_DROPBEAR_CLIENT y
		set_config_value "${br_output}/.config" BR2_PACKAGE_LIBPCAP y
		set_config_value "${br_output}/.config" BR2_PACKAGE_TCPDUMP y
	else
		set_config_value "${br_output}/.config" BR2_PACKAGE_DROPBEAR_CLIENT "# BR2_PACKAGE_DROPBEAR_CLIENT is not set"
	fi
	set_config_value "${br_output}/.config" BR2_PACKAGE_DROPBEAR_DISABLE_REVERSEDNS y
	set_config_value "${br_output}/.config" BR2_PACKAGE_DROPBEAR_LOCALOPTIONS_FILE "\"${localoptions}\""
else
	set_config_value "${br_output}/.config" BR2_PACKAGE_DROPBEAR "# BR2_PACKAGE_DROPBEAR is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_DROPBEAR_CLIENT "# BR2_PACKAGE_DROPBEAR_CLIENT is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_DROPBEAR_SMALL "# BR2_PACKAGE_DROPBEAR_SMALL is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_DROPBEAR_DISABLE_REVERSEDNS "# BR2_PACKAGE_DROPBEAR_DISABLE_REVERSEDNS is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_DROPBEAR_LOCALOPTIONS_FILE "# BR2_PACKAGE_DROPBEAR_LOCALOPTIONS_FILE is not set"
fi
if $lab_tools; then
	set_config_value "${br_output}/.config" BR2_PACKAGE_LIBPCAP y
	set_config_value "${br_output}/.config" BR2_PACKAGE_TCPDUMP y
	set_config_value "${br_output}/.config" BR2_PACKAGE_MICROPYTHON_NOMMU y
else
	set_config_value "${br_output}/.config" BR2_PACKAGE_LIBPCAP "# BR2_PACKAGE_LIBPCAP is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_TCPDUMP "# BR2_PACKAGE_TCPDUMP is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_MICROPYTHON_NOMMU "# BR2_PACKAGE_MICROPYTHON_NOMMU is not set"
fi
# Disable obsolete single-applet variants in reused build directories.
set_config_value "${br_output}/.config" BR2_PACKAGE_BUSYBOX_DAEMONS "# BR2_PACKAGE_BUSYBOX_DAEMONS is not set"
set_config_value "${br_output}/.config" BR2_PACKAGE_BUSYBOX_UDHCPC "# BR2_PACKAGE_BUSYBOX_UDHCPC is not set"
if $lab_profile; then
	# The PSRAM-to-flash A/B commit request is deliberately restricted to the
	# m3-lab USB configuration workflow.  Other profiles may read the boot
	# image, but cannot stage a durable replacement.
	set_config_value "${br_output}/.config" BR2_PACKAGE_BOOT_COMMIT y
	set_config_value "${br_output}/.config" BR2_PACKAGE_BOOTSYNCD y
	# Signed regulatory.db for country= in config.txt (#32).
	set_config_value "${br_output}/.config" BR2_PACKAGE_WIRELESS_REGDB y
	# <hostname>.local (#25); mdnsd/avahi need fork().
	set_config_value "${br_output}/.config" BR2_PACKAGE_MDNS_ANSWER y
	# Respawn daemons without a resident BusyBox subshell each.
	set_config_value "${br_output}/.config" BR2_PACKAGE_RESPAWN y
	# PID 1, the SSH listener, logging and both IPv4 DHCP roles.
	set_config_value "${br_output}/.config" BR2_PACKAGE_LAB_SERVICES y
	# A setuid su-only BusyBox: m5 -> root over SSH (#37).
	set_config_value "${br_output}/.config" BR2_PACKAGE_BUSYBOX_SU y
	# awk, less, tar, wget, top, ... from a third BusyBox, loaded only when run.
	set_config_value "${br_output}/.config" BR2_PACKAGE_BUSYBOX_TOOLS y
	set_config_value "${br_output}/.config" BR2_PACKAGE_BUSYBOX_COMPACT y
	# PR_SET_SYSTEM_WORK wrapper so system scripts keep system-side
	# NOMMU classification when a user starts them (#50 round 4).
	set_config_value "${br_output}/.config" BR2_PACKAGE_RUN_SYSTEM y
	# First-boot SoftAP credentials QR on the Tab5 panel (#4), and the
	# evdev-to-panel touch demo (#33).  Both packages only exist on
	# Tab5 builds.
	if [[ "$board" == tab5 ]]; then
		set_config_value "${br_output}/.config" BR2_PACKAGE_WIFI_QR y
		set_config_value "${br_output}/.config" BR2_PACKAGE_TOUCH_DOTS y
		# TTY+touch one-shot event reader for the m5-config
		# panel-console touch menus (#42).
		set_config_value "${br_output}/.config" BR2_PACKAGE_M5_KEY y
		set_config_value "${br_output}/.config" BR2_PACKAGE_PCM_SINE y
		set_config_value "${br_output}/.config" BR2_PACKAGE_PCM_REC y
		set_config_value "${br_output}/.config" BR2_PACKAGE_PCM_PLAY y
		# Raw-HCI LE scan/advertise tools for the C6 hci0 (#34).
		set_config_value "${br_output}/.config" BR2_PACKAGE_HCI_TOOLS y
		# BLE keyboard: mgmt pair/bond + HOGP->UHID client (#41).
		set_config_value "${br_output}/.config" BR2_PACKAGE_BLE_KBD y
		# One-shot camera frame tool for /dev/cam0 (0140).
		set_config_value "${br_output}/.config" BR2_PACKAGE_CAM_DUMP y
	else
		set_config_value "${br_output}/.config" BR2_PACKAGE_WIFI_QR "# BR2_PACKAGE_WIFI_QR is not set"
		set_config_value "${br_output}/.config" BR2_PACKAGE_TOUCH_DOTS "# BR2_PACKAGE_TOUCH_DOTS is not set"
		set_config_value "${br_output}/.config" BR2_PACKAGE_M5_KEY "# BR2_PACKAGE_M5_KEY is not set"
		set_config_value "${br_output}/.config" BR2_PACKAGE_PCM_SINE "# BR2_PACKAGE_PCM_SINE is not set"
		set_config_value "${br_output}/.config" BR2_PACKAGE_PCM_REC "# BR2_PACKAGE_PCM_REC is not set"
		set_config_value "${br_output}/.config" BR2_PACKAGE_PCM_PLAY "# BR2_PACKAGE_PCM_PLAY is not set"
		set_config_value "${br_output}/.config" BR2_PACKAGE_HCI_TOOLS "# BR2_PACKAGE_HCI_TOOLS is not set"
		set_config_value "${br_output}/.config" BR2_PACKAGE_BLE_KBD "# BR2_PACKAGE_BLE_KBD is not set"
		set_config_value "${br_output}/.config" BR2_PACKAGE_CAM_DUMP "# BR2_PACKAGE_CAM_DUMP is not set"
	fi
else
	set_config_value "${br_output}/.config" BR2_PACKAGE_LAB_SERVICES "# BR2_PACKAGE_LAB_SERVICES is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_BOOT_COMMIT "# BR2_PACKAGE_BOOT_COMMIT is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_BOOTSYNCD "# BR2_PACKAGE_BOOTSYNCD is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_WIFI_QR "# BR2_PACKAGE_WIFI_QR is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_TOUCH_DOTS "# BR2_PACKAGE_TOUCH_DOTS is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_M5_KEY "# BR2_PACKAGE_M5_KEY is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_PCM_SINE "# BR2_PACKAGE_PCM_SINE is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_PCM_REC "# BR2_PACKAGE_PCM_REC is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_PCM_PLAY "# BR2_PACKAGE_PCM_PLAY is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_HCI_TOOLS "# BR2_PACKAGE_HCI_TOOLS is not set"
	set_config_value "${br_output}/.config" BR2_PACKAGE_CAM_DUMP "# BR2_PACKAGE_CAM_DUMP is not set"
fi
set_config_value "${br_output}/.config" BR2_ROOTFS_OVERLAY "\"${rootfs_overlay}\""
set_config_value "${br_output}/.config" BR2_ROOTFS_POST_BUILD_SCRIPT "\"${post_build_scripts}\""
set_config_value "${br_output}/.config" BR2_ROOTFS_USERS_TABLES "\"${users_table}\""
if $c68_top_profile; then
	if [[ -n "${busybox_fragments:-}" ]]; then
		busybox_fragments="${busybox_fragments} ${c68_profile_stage}/busybox.fragment"
	else
		busybox_fragments="${c68_profile_stage}/busybox.fragment"
	fi
fi
if [[ -n "${busybox_fragments:-}" ]]; then
	set_config_value "${br_output}/.config" \
		BR2_PACKAGE_BUSYBOX_CONFIG_FRAGMENT_FILES "\"${busybox_fragments}\""
else
	set_config_value "${br_output}/.config" \
		BR2_PACKAGE_BUSYBOX_CONFIG_FRAGMENT_FILES \
		"# BR2_PACKAGE_BUSYBOX_CONFIG_FRAGMENT_FILES is not set"
fi
if $network_profile; then
	set_config_value "${br_output}/.config" BR2_PACKAGE_WPA_SUPPLICANT_AP_SUPPORT y
	set_config_value "${br_output}/.config" BR2_PACKAGE_WPA_SUPPLICANT_CTRL_IFACE y
fi
make "${make_args[@]}" olddefconfig
printf '%s\n' "$profile_identity" >"$profile_stamp"
if ! $c68_top_profile &&
	grep -Fq "c68-profile/busybox.fragment" "${br_output}/.config"; then
	echo "UP profile gate failed: C68 BusyBox fragment leaked into UP config" >&2
	exit 1
fi
# Only successful builds may seed the next incremental build. Invalidate
# the old stamp before dirclean so a failed build cannot appear reusable.
declare -A lab_keys=()
refresh_lab_package() {
	local name=$1 key stamp="$br_output/.reuse-$1.sha256"
	shift
	if $lab_profile && [[ ${P4_PACKAGE_REUSE:-0} == 1 ]]; then
		key=$(python3 "$script_dir/tools/package-inputs.py" \
			"$script_dir/tools/package-inputs.py" "$script_dir/build-m1.sh" \
			"$br_output/.config" "$buildroot_for_make/package/$name" \
			"$global_patch_stage" "$external_root/package/board-profiles" "$@")
		lab_keys[$name]=$key
		if [[ $(cat "$stamp" 2>/dev/null) == "$key" ]]; then
			echo "Reusing unchanged lab package $name" >&2
			return 0
		fi
	fi
	rm -f -- "$stamp"
	make "${make_args[@]}" "$name-dirclean"
}
if $network_profile; then
	# ESP-Hosted is supplied through a local, version-locked source tree and
	# receives board patches from BR2_EXTERNAL.  Buildroot does not track a
	# changed patch file as a package dependency, so discard only this package
	# before each network-profile build.  The kernel, toolchain, download cache,
	# and compiler cache remain intact while ensuring the tested module matches
	# the checked-in patch series.
	make "${make_args[@]}" esp-hosted-ng-dirclean
	refresh_lab_package wpa_supplicant
	read -r -a fragments_for_cache <<<"$busybox_fragments"
	refresh_lab_package busybox "${fragments_for_cache[@]}"
	# The non-lab S40network shares the module loader and process helpers
	# with bootsyncd, outside its own local-site source checksum.
	if ! $lab_profile; then
		make "${make_args[@]}" network-minimal-dirclean
	fi
fi
if $lab_profile; then
	# start.S and watch-io.h live outside lab-services' package checksum.
	make "${make_args[@]}" lab-services-dirclean
	# Rebuild the local shell even when only the ISA selector changed.
	make "${make_args[@]}" respawn-dirclean
fi
if $ssh_profile; then
	# Dropbear's localoptions header is appended during its extract hook.  A
	# reused Buildroot output otherwise keeps the previous profile's generated
	# header even when BR2_PACKAGE_DROPBEAR_LOCALOPTIONS_FILE changes.
	refresh_lab_package dropbear "$localoptions"
fi
if [[ "${C68_L3_SMOKE:-0}" == "1" ]]; then
	# The L3 endpoint is a kernel patch, so a reused linux-custom tree can
	# otherwise retain the previous 0045+0047 image without applying 0048.
	make "${make_args[@]}" linux-dirclean
fi
if [[ "${CMD53_RETENTION_BB:-0}" == "1" ]]; then
	# nm PA is baked into rendered 0052. A reused linux-custom tree can keep
	# a previous PA even when profile_identity also lists the new one, so
	# retention BB always discards the kernel build directory.
	make "${make_args[@]}" linux-dirclean
fi
# Buildroot applies kernel patches only at extract time.  A reused
# linux-custom tree would silently keep the previous series when a patch is
# added, removed or edited, so discard it whenever the staged series changes.
# Include the effective kernel fragment so a config-only change (such as
# enabling inotify on Tab5) also invalidates a reused linux-custom tree.
kernel_patch_sum=$(
	{ sha256sum < "$kernel_config_fragment"; (cd "$patch_stage" && sha256sum -- *); } |
		sha256sum | cut -d' ' -f1
)
kernel_patch_stamp="${br_output}/.kernel-patches.sha256"
if [[ "$(cat "$kernel_patch_stamp" 2>/dev/null)" != "$kernel_patch_sum" ]]; then
	make "${make_args[@]}" linux-dirclean
	echo "$kernel_patch_sum" >"$kernel_patch_stamp"
fi
# The staged DTS is rsynced into the kernel tree only by the build step, so a
# changed DTS (a repository edit or SDIO_MAX_KHZ) needs linux-rebuild
# to reach the DTB; Buildroot does not track it.
dts_sum=$(cd "$dts_stage" && find . -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)
dts_stamp="${br_output}/.dts.sha256"
if [[ "$(cat "$dts_stamp" 2>/dev/null)" != "$dts_sum" ]]; then
	if [[ -f "${br_output}/build/linux-custom/.stamp_built" ]]; then
		echo "Staged DTS changed; rebuilding the kernel and DTB" >&2
		make "${make_args[@]}" linux-rebuild
	fi
	echo "$dts_sum" >"$dts_stamp"
fi
# Buildroot does not rebuild a package when its .mk, config or patches change,
# and a local-site package (package/<name>/src) is rsynced only when its build
# directory is created, so a reused output keeps the old binary (busybox-tools
# kept its old applet list).  Discard that one package whenever its tree
# changes.
for pkg_dir in "$external_root"/package/*/; do
	pkg_dir=${pkg_dir%/}
	pkg_name=$(basename -- "$pkg_dir")
	[[ -f "${pkg_dir}/${pkg_name}.mk" ]] || continue
	pkg_sum=$(cd "$pkg_dir" && find . -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)
	if [[ "$pkg_name" == bootsyncd ]]; then
		pkg_sum=$(printf "%s\n" "$pkg_sum" "NTP_NATIVE=${NTP_NATIVE:-1}" "BOOTSYNC_ZBB=${BOOTSYNC_ZBB:-0}" | sha256sum | cut -d" " -f1)
	fi
	pkg_stamp="${br_output}/.pkg-${pkg_name}.sha256"
	if [[ "$(cat "$pkg_stamp" 2>/dev/null)" != "$pkg_sum" ]]; then
		make "${make_args[@]}" "${pkg_name}-dirclean"
		echo "$pkg_sum" >"$pkg_stamp"
	fi
done
if [[ "${LINUX_ONLY:-0}" == "1" ]]; then
	make "${make_args[@]}" linux-dirclean
	make "${make_args[@]}" linux
	wdt_crash_fail_closed_after_linux
	wdt_inject_fail_closed_after_linux
	c68_fail_closed_after_linux
	echo "Linux-only rebuild complete: ${br_output}/images/Image"
	exit 0
fi
make "${make_args[@]}" all
for name in "${!lab_keys[@]}"; do
	stamp="$br_output/.reuse-$name.sha256"
	printf '%s\n' "${lab_keys[$name]}" >"$stamp.tmp"
	mv -f -- "$stamp.tmp" "$stamp"
done
wdt_crash_fail_closed_after_linux
wdt_inject_fail_closed_after_linux

# Catch a stale Buildroot host toolchain before any image is considered
# flashable.  The P4 HP core is RV32IMAC; a previous output directory can keep
# an older GCC configured for the default G/IMAFD profile even after
# olddefconfig selects the custom ISA.  Rebuilding must therefore fail closed
# rather than producing a userland with illegal F/D instructions.
target_cc="${br_output}/host/bin/riscv32-buildroot-linux-uclibc-gcc"
[[ -x "$target_cc" ]] || {
	echo "toolchain check failed: missing $target_cc" >&2
	exit 1
}
target_flags=$("$target_cc" -Q --help=target 2>/dev/null)
target_abi=$(awk '$1 == "-mabi=" { print $2 }' <<<"$target_flags")
target_march=$(awk '$1 == "-march=" { print $2 }' <<<"$target_flags")
[[ "$target_abi" == ilp32 ]] || {
	echo "toolchain check failed: GCC default ABI is not ilp32" >&2
	"$target_cc" -Q --help=target | grep -E 'mabi|march' >&2 || true
	exit 1
}
[[ "$target_march" == rv32imac* ]] || {
	echo "toolchain check failed: GCC default ISA is not rv32imac" >&2
	"$target_cc" -Q --help=target | grep -E 'mabi|march' >&2 || true
	exit 1
}

kernel_config="${br_output}/build/linux-custom/.config"
if [[ -n "${P4_KERNEL_LAB:-}" ]]; then
	python3 "$script_dir/tools/kernel-lab.py" "$kernel_config" "$P4_KERNEL_LAB" --check
fi
if [[ "${P4_KERNEL_TRIM:-none}" != none ]]; then
	python3 "${script_dir}/tools/trim-schedulers.py" "$kernel_config" "$P4_KERNEL_TRIM" --check
fi
for expected in \
	"CONFIG_32BIT=y" \
	"# CONFIG_MMU is not set" \
	"CONFIG_BINFMT_FLAT=y"; do
	grep -Fqx -- "${expected}" "${kernel_config}" || {
		echo "kernel config check failed: ${expected}" >&2
		exit 1
	}
done
if $network_profile; then
	for expected in \
		"CONFIG_MMC=y" \
		"CONFIG_MMC_DW=y" \
		"CONFIG_MODULES=y" \
		"CONFIG_WLAN=y" \
		"CONFIG_CFG80211=y" \
		"CONFIG_SERIAL_ESP32_ACM=y"; do
		grep -Fqx -- "${expected}" "${kernel_config}" || {
			echo "M2 kernel config check failed: ${expected}" >&2
			exit 1
		}
	done
fi
if [[ "$board" == "tab5" ]]; then
	# olddefconfig drops a line without a word when a dependency is
	# missing, so the panel, its mmap on a kernel without an MMU (#15),
	# the touch panel and the keyboard are checked in the result.
	for expected in \
		"CONFIG_FB_SIMPLE=y" \
		"CONFIG_FB_PROVIDE_GET_FB_UNMAPPED_AREA=y" \
		"CONFIG_TOUCHSCREEN_ST7123=y" \
		"CONFIG_KEYBOARD_TAB5=y" \
		"CONFIG_GPIO_PI4IOE5V6408=y" \
		"CONFIG_SENSORS_INA2XX=y" \
		"CONFIG_BMI270_I2C=y" \
		"CONFIG_RTC_DRV_DS1307=y" \
		"CONFIG_PWM_ESP32P4_LEDC=y" \
		"CONFIG_BACKLIGHT_PWM=y" \
		"CONFIG_POWER_RESET_TAB5_PWROFF=y" \
		"CONFIG_POWER_SUPPLY=y" \
		"CONFIG_CHARGER_GPIO=y" \
		"CONFIG_BATTERY_TAB5=y" \
		"CONFIG_GPIO_SYSFS=y" \
		"CONFIG_USB_DWC2_HOST=y" \
		"CONFIG_USB_STORAGE=y" \
		"CONFIG_USB_HID=y" \
		"CONFIG_SPI_GPIO=y" \
		"CONFIG_SPI_ESP32P4_FASTBB=y" \
		"CONFIG_MMC_SPI=y"; do
		grep -Fqx -- "${expected}" "${kernel_config}" || {
			echo "Tab5 kernel config check failed: ${expected}" >&2
			exit 1
		}
	done
fi
if [[ "$stacktrace_diagnostics" == "1" ]]; then
	for expected in \
		"CONFIG_STACKTRACE=y" \
		"CONFIG_KALLSYMS=y" \
		"CONFIG_KALLSYMS_ALL=y" \
		"CONFIG_DEBUG_INFO=y" \
		"CONFIG_DEBUG_INFO_DWARF4=y" \
		"CONFIG_FRAME_POINTER=y"; do
		grep -Fqx -- "${expected}" "${kernel_config}" || {
			echo "stacktrace diagnostic config check failed: ${expected}" >&2
			exit 1
		}
	done
fi
if $ssh_profile; then
	grep -Fqx -- "BR2_PACKAGE_DROPBEAR=y" "${br_output}/.config" || {
		echo "SSH profile config check failed: BR2_PACKAGE_DROPBEAR=y" >&2
		exit 1
	}
	if $lab_profile; then
		for expected in \
			"BR2_PACKAGE_BOOT_COMMIT=y" \
			"BR2_PACKAGE_BOOTSYNCD=y" \
			"BR2_PACKAGE_WIRELESS_REGDB=y" \
			"BR2_PACKAGE_MDNS_ANSWER=y" \
			"BR2_PACKAGE_RESPAWN=y" \
			"BR2_PACKAGE_LAB_SERVICES=y" \
			"BR2_PACKAGE_BUSYBOX_SU=y" \
			"BR2_PACKAGE_BUSYBOX_TOOLS=y" \
			"BR2_PACKAGE_BUSYBOX_COMPACT=y" \
			"# BR2_PACKAGE_BUSYBOX_DAEMONS is not set" \
			"# BR2_PACKAGE_BUSYBOX_UDHCPC is not set"; do
			grep -Fqx -- "${expected}" "${br_output}/.config" || {
				echo "m3-lab config check failed: ${expected}" >&2
				exit 1
			}
		done
		[[ -x "${br_output}/target/usr/lib/board/bootsyncd" ]] || {
			echo "m3-lab check failed: native bootsyncd missing" >&2
			exit 1
		}
		[[ -x "${br_output}/target/usr/lib/board/link-txpower" ]] || {
			echo "m3-lab check failed: link TX power helper missing" >&2
			exit 1
		}
		[[ -x "${br_output}/target/usr/sbin/boot-commit" ]] || {
			echo "m3-lab check failed: boot commit helper missing" >&2
			exit 1
		}
		for link in sbin/init usr/sbin/inetd sbin/syslogd sbin/udhcpc usr/sbin/udhcpd; do
			case "$link" in
				usr/*) daemon_target="../../usr/lib/board/${link##*/}" ;;
				*) daemon_target="../usr/lib/board/${link##*/}" ;;
			esac
			[[ -x "${br_output}/target/$link" &&
			   "$(readlink "${br_output}/target/$link")" == "$daemon_target" &&
			   "$(head -c 4 "${br_output}/target/$link")" == bFLT ]] || {
				echo "m3-lab check failed: expected native $link -> $daemon_target" >&2
				exit 1
			}
		done
		# /bin/su points at the small su-only BusyBox (#37).
		[[ "$(readlink "${br_output}/target/bin/su")" == *busybox-su ]] || {
			echo "m3-lab check failed: /bin/su does not point at busybox-su" >&2
			exit 1
		}
		# The setuid files are exactly the main BusyBox (Buildroot's
		# BUSYBOX_PERMISSIONS; ping keeps root, other applets drop
		# root) and busybox-su.  The permissions table applies the bit only
		# inside the image (target/ keeps 0755), so read the squashfs.
		setuid=$("${br_output}/host/bin/unsquashfs" -lln \
			"${br_output}/images/rootfs.squashfs" | awk '$1 ~ /^-..s/ {print $1, $2, $NF}')
		[[ "$setuid" == "-rwsr-xr-x 0/0 squashfs-root/bin/busybox"$'\n'"-rwsr-xr-x 0/0 squashfs-root/bin/busybox-su" ]] || {
			echo "m3-lab check failed: setuid files in rootfs.squashfs: ${setuid:-none}" >&2
			exit 1
		}
		# Each exec copies the whole image; one allocation must fit 512 KB.
		su_bytes=$(stat -c %s "${br_output}/target/bin/busybox-su")
		(( su_bytes < 256 * 1024 )) || {
			echo "m3-lab check failed: busybox-su is ${su_bytes} bytes" >&2
			exit 1
		}
		# Small applet images keep common pipeline stages off the two
		# full ~440 KiB bFLT executables. Include the stack in the budget.
		compact_variants=(io codec)
		if $lab_tools; then compact_variants+=(net); fi
		for variant in "${compact_variants[@]}"; do
			python3 "${external_root}/package/busybox-compact/compact.py" \
				check "$variant" "${br_output}/build/busybox-compact-"*/"$variant" "${br_output}/target"
		done
		tools_bytes=$(stat -c %s "${br_output}/target/bin/busybox-tools")
		(( tools_bytes < 480 * 1024 )) || {
			echo "m3-lab check failed: busybox-tools is ${tools_bytes} bytes" >&2
			exit 1
		}
		# MicroPython (bFLT -r) is loaded whole into one allocation: text,
		# data and bss (header bss_end) plus the stack must stay under the
		# 512 KB block with room for the kernel's extras (#34).
		read -r mpy_bss_end mpy_stack < <(od -An -tu4 --endian=big -j 20 -N 8 \
			"${br_output}/target/usr/bin/micropython")
		(( mpy_bss_end + mpy_stack < 496 * 1024 )) || {
			echo "m3-lab check failed: micropython needs $((mpy_bss_end + mpy_stack)) bytes of RAM" >&2
			exit 1
		}
		for link in usr/bin/awk usr/bin/less bin/tar usr/bin/wget usr/bin/top usr/bin/free usr/bin/chpst \
			usr/bin/who usr/bin/w usr/bin/users usr/bin/last; do
			[[ "$(readlink "${br_output}/target/${link}")" == *busybox-tools ]] || {
				echo "m3-lab check failed: ${link} does not point at busybox-tools" >&2
				exit 1
			}
		done
		if [[ "$board" == tab5 ]]; then
			grep -Fqx -- "BR2_PACKAGE_WIFI_QR=y" "${br_output}/.config" || {
				echo "m3-lab config check failed: BR2_PACKAGE_WIFI_QR=y" >&2
				exit 1
			}
			[[ -x "${br_output}/target/usr/bin/wifi-qr" ]] || {
				echo "m3-lab check failed: wifi-qr missing" >&2
				exit 1
			}
			grep -Fqx -- "BR2_PACKAGE_TOUCH_DOTS=y" "${br_output}/.config" || {
				echo "m3-lab config check failed: BR2_PACKAGE_TOUCH_DOTS=y" >&2
				exit 1
			}
			[[ -x "${br_output}/target/usr/bin/touch-dots" ]] || {
				echo "m3-lab check failed: touch-dots missing" >&2
				exit 1
			}
			[[ -x "${br_output}/target/usr/bin/m5-key" ]] || {
				echo "m3-lab check failed: m5-key missing" >&2
				exit 1
			}
		fi
		for opt in INETD SYSLOGD UDHCPD UDHCPC; do
			grep -Fqx -- "# CONFIG_${opt} is not set" \
				"${br_output}"/build/busybox-[0-9]*/.config || {
				echo "m3-lab check failed: full BusyBox still has ${opt}" >&2
				exit 1
			}
		done
	fi
	if $lab_tools; then
		for expected in \
			"BR2_PACKAGE_DROPBEAR_CLIENT=y" \
			"BR2_PACKAGE_LIBPCAP=y" \
			"BR2_PACKAGE_TCPDUMP=y"; do
			grep -Fqx -- "${expected}" "${br_output}/.config" || {
				echo "m3-lab config check failed: ${expected}" >&2
				exit 1
			}
		done
		[[ -x "${br_output}/target/usr/bin/dbclient" || \
		   -x "${br_output}/target/usr/sbin/dbclient" ]] || {
			echo "m3-lab check failed: Dropbear client missing" >&2
			exit 1
		}
		[[ -x "${br_output}/target/usr/bin/tcpdump" || \
		   -x "${br_output}/target/usr/sbin/tcpdump" ]] || {
			echo "m3-lab check failed: tcpdump missing" >&2
			exit 1
		}
	else
		grep -Fqx -- "# BR2_PACKAGE_DROPBEAR_CLIENT is not set" "${br_output}/.config" || {
			echo "SSH profile config check failed: Dropbear client must stay disabled" >&2
			exit 1
		}
		if $lab_profile; then
			for stale in usr/bin/dbclient usr/bin/tcpdump usr/sbin/tcpdump \
				usr/bin/micropython usr/bin/python usr/bin/python3 \
				usr/bin/dropbearconvert usr/bin/nc; do
				[[ ! -e "${br_output}/target/${stale}" && ! -L "${br_output}/target/${stale}" ]] || {
					echo "m3-lab check failed: LAB_TOOLS=0 image still has /${stale}" >&2
					exit 1
				}
			done
		fi
	fi
	[[ -x "${br_output}/target/usr/sbin/inetd" ]] || {
		echo "SSH profile check failed: inetd missing" >&2
		exit 1
	}
	[[ -x "${br_output}/target/usr/sbin/dropbear" ]] || {
		echo "SSH profile check failed: Dropbear missing" >&2
		exit 1
	}
fi
if grep -Eq '^CONFIG_64BIT=' "${kernel_config}"; then
	echo "kernel config check failed: CONFIG_64BIT must be disabled" >&2
	exit 1
fi

c68_fail_closed_after_linux

if $c68_top_profile; then
	[[ -x "${br_output}/target/bin/top" ||
	   -x "${br_output}/target/usr/bin/top" ]] || {
		echo "C68_GATE_FAIL: BusyBox top is missing from the target rootfs" >&2
		exit 1
	}
	for top_option in \
		CONFIG_TOP=y \
		CONFIG_FEATURE_TOP_CPU_USAGE_PERCENTAGE=y \
		CONFIG_FEATURE_TOP_CPU_GLOBAL_PERCENTS=y \
		CONFIG_FEATURE_TOP_SMP_CPU=y \
		CONFIG_FEATURE_TOP_SMP_PROCESS=y \
		CONFIG_FEATURE_TOPMEM=y; do
		python3 - "${br_output}/build" "$top_option" <<'PY'
from pathlib import Path
import sys

build_root, expected = sys.argv[1:]
configs = sorted(Path(build_root).glob("busybox-*/.config"))
if not any(expected in path.read_text(encoding="utf-8", errors="replace").splitlines()
           for path in configs):
    raise SystemExit(
        f"C68_GATE_FAIL: BusyBox config is missing {expected}"
    )
PY
	done
fi

profile_fail_closed_after_rootfs
# #55: the tree must be free of the old name outside history/compat.
python3 "${script_dir}/tests/check-old-names.py" "${firmware_root}"
printf '%s\n' "$profile_identity" >"$profile_stamp"
if [[ ${LEGAL_INFO:-0} == 1 ]]; then
	rm -rf -- "${br_output}/legal-info"
	make "${make_args[@]}" legal-info
fi
echo "${profile^^} Buildroot build complete: ${br_output}/images"
