#!/bin/sh
# Run only under the disposable test DTB, after mounting /tmp and /run as tmpfs.
set -e
trap 'echo "MB_EXIT $?"' EXIT
[ ! -e /run/.bootsync-ready ] && [ ! -e /tmp/boot.img ] || exit 2
mkdir -p /tmp/udc /tmp/test /tmp/test/.ssh
export RUN_SYSTEM_CLASS_UDC_ROOT=/tmp/udc M5CFG_SAVE_WAIT=0 M5CFG_APPLY_WAIT=0
export M5CFG_BOOT_MNT=/tmp/test M5CFG_HOME_M5=/tmp/test M5CFG_HOME_ROOT=/tmp/test
export M5CFG_TMP=/tmp/test
touch /tmp/isolated-test
printf '1\n0\n0\n' > /tmp/keys
printf 'password=masked\n' > /tmp/test/credentials.txt
printf 'network={\n ssid="Guest Room"\n mode=2\n}\n' >/tmp/test/wpa_supplicant.conf
echo MB_START
for name in factory comments configured; do
 case $name in
  factory) cp /fixture /tmp/test/config.txt ;;
  comments)
   n=0
   while [ "$n" -lt 100 ]; do
    echo "# synthetic comment $n for the configuration reader"
    n=$((n+1))
   done > /tmp/test/config.txt
   cat /fixture >> /tmp/test/config.txt ;;
  configured)
   printf 'hostname=sample\nchannel=6\nwifi_mode=sta\nwifi_ssid=sample\nwifi_psk=masked\nwifi_ap_prefix=24\n' >/tmp/test/config.txt
   cat /fixture >>/tmp/test/config.txt ;;
 esac
 for program in /previous /usr/bin/m5-config /zbs; do
  "$program" get hostname > /tmp/result
  "$program" get hostname channel wifi_mode wifi_ssid wifi_psk password wifi_ap_prefix >> /tmp/result
  "$program" list >> /tmp/result
  if [ "$program" = /previous ]; then cp /tmp/result /tmp/expected
  else cmp /tmp/result /tmp/expected || exit 1; fi
 done
 echo "MB_MATCH $name"
 /bench "$name"
done
echo MB_OK
