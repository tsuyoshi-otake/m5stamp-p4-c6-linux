# WPA profile comparison (#46)

Set `P4_WPA_COMPACT=1` on an M3-lab build for an experimental
station/SoftAP configuration without Wi-Fi Direct, TDLS, file debugging,
multi-interface matching or D-Bus introspection. Keep the default for
custom configurations using those facilities. In particular, P2P options
may become unknown to the parser. This switch leaves the selected
supplicant control interface, AP, TLS, SAE, PMF, roaming and radio options
alone. Configuration fails if AP or the control socket disappears.

`sh linux/tests/test-wpa-compact.sh` checks both guards and repeated
application to a fixture. Build two clean output trees with the same
source lock and LAB_TOOLS value. Inspect both wpa_supplicant/.config
files, map and bFLT sizes. On hardware measure the pool at steady state
and at reconnect for STA (including WPA3/PMF) and SoftAP, test wpa_cli,
DHCP and custom configuration import. The test fixture makes no claim
about linked size, working set or actual radio operation.
