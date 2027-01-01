#!/bin/sh
# Run the actual configuration functions in a disposable host-side tree.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
mkdir -p "$d/run" "$d/tmp" "$d/boot" "$d/etc/board" "$d/dev"
sh "$here/network-host.sh" "$d" settings
(cd "$d" && ./settings)

# The runtime probe only parses a supplied fixture. It must reject a corrupt
# fixture and must not place secrets in its output.
sh "$here/network-host.sh" "$d" profile
printf '\357\273\277\t wifi_ssid \t=  "example = AP "  \r\nwifi_mode= a p \r\n wifi_psk = "12345678"\r\nwifi_pmf= 1 \r\nhostname=board\r\nwatchdog=1\r\nssh_password_auth=yes\r\nwifi_ssid=unused\n' > "$d/config"
"$d/profile" "$d/config" > "$d/output"
test ! -s "$d/output"
printf '%s\n' 'wifi_ssid=wrong' > "$d/config"
if "$d/profile" "$d/config"; then exit 1; fi
