#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
for k in AP CTRL_IFACE SAE IEEE80211W IEEE80211R IEEE80211AX IEEE80211AC PKCS12 INTERNAL_LIBTOMMATH_FAST BGSCAN_SIMPLE DRIVER_NL80211; do
	echo "CONFIG_$k=y"
done >"$t/keep"
echo 'CONFIG_TLS=internal' >>"$t/keep"
for k in P2P TDLS MATCH_IFACE CTRL_IFACE_DBUS_INTRO DEBUG_FILE; do echo "CONFIG_$k=y"; done >"$t/trim"
cat "$t/keep" "$t/trim" >"$t/full"
cat >"$t/check.mk" <<'END'
include buildroot-external/package/board-profiles/wpa-compact.mk
check:
	$(foreach h,$(WPA_SUPPLICANT_POST_CONFIGURE_HOOKS),$($(h)))
	@true
END
try_profile() {
	make -s -f "$t/check.mk" BR2_PACKAGE_LAB_SERVICES="$1" P4_WPA_COMPACT="$2" WPA_SUPPLICANT_CONFIG="$t/test" check
}
cp "$t/full" "$t/test"
try_profile y 0
try_profile n 1
cmp "$t/test" "$t/full"
try_profile y 1
try_profile y 1
grep -v '^#' "$t/test" | cmp - "$t/keep"
echo "WPA compact opt-in PASS"
