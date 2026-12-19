#!/usr/bin/env python3
"""Static fail-closed checks for M3-lab USB ownership and A/B durability."""

from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[2]


def read(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8")


def main() -> None:
    readme = read("README.md")
    bootsync = read(
        "linux/m3-lab/rootfs-overlay/usr/sbin/bootsyncd"
    )
    updater = read(
        "linux/m3-lab/rootfs-overlay/usr/sbin/update-status"
    )
    network = read("linux/m3-lab/rootfs-overlay/etc/init.d/S40network")
    lun = read("linux/m3-lab/rootfs-overlay/usr/sbin/usb-lun")
    shim = read("linux/boot-shim/main/main.c")
    shim_contract = read("linux/boot-shim/main/boot_ab.h")
    commit_helper = read(
        "linux/buildroot-external/package/boot-commit/src/"
        "boot-commit.c"
    )
    fragment = read("linux/m3-lab/kernel.config.fragment")

    s05 = read("linux/m3-lab/rootfs-overlay/etc/init.d/S05tmpfs")
    build = read("linux/build-m1.sh")

    # README content is allowed to differ per board, so which board this
    # repository documents is taken from the release workflow's ES_BOARD
    # (Tab5 sets it explicitly; the Stamp repo leaves the stamp-p4 default).
    release_yml = read(".github/workflows/release.yml")
    is_tab5 = "ES_BOARD: tab5" in release_yml
    assert "Reboot Persistence" not in readme
    if is_tab5:
        # The Tab5 has no USB gadget, so its README must not carry the
        # Stamp's drive flow (eject, autorun).
        assert "Eject / Safely Remove" not in readme
        assert "Autorun from the USB drive" not in readme
    else:
        # The Stamp-P4 README documents the USB drive flow the board has.
        assert "Eject / Safely Remove" in readme
        assert "Saved to flash" in readme
        assert "inactive flash slot" in readme
        assert "No eject or reboot is needed" in readme
        assert "riscv32-linux-gcc -Os -fPIC -Wl,-elf2flt" in readme
        assert "### 5. Autorun from the USB drive (Pico-style)" in readme

    assert 'if [ "$LUN_STATE" = device-owned ]; then' in bootsync
    assert 'IMPORT_MODE=eject' in bootsync and 'read_generation' in bootsync
    assert "mount -t vfat -o ro,loop" in bootsync
    assert 'BOOT_COMMIT="/usr/sbin/boot-commit"' in bootsync
    assert '"$BOOT_COMMIT" "$SNAP_IMG"' in bootsync
    assert "forced_eject" not in bootsync
    # An edit is saved once the host stops writing, without an eject: the
    # 1 s poll compares mtimes with shell builtins and execs nothing.
    assert '[ "$BOOT_IMG" -nt "$SEEN_REF" ]' in bootsync
    assert 'touch -r "$BOOT_IMG" "$SEEN_REF"' in bootsync
    assert "touch -r /tmp/boot.img /run/.bootsync-seen" in s05
    # The kernel writes flash (patch 0072); bootsync reboots only when it
    # could not (exit 2), or for a factory reset.
    assert 'FLASH_HASH_FILE="/run/.boot-flash-md5"' in bootsync
    assert 'if [ "$rc" -eq 2 ] && auto_reboot_enabled; then' in bootsync
    assert "\n\t\treboot\n" in bootsync
    assert "/run/.boot-flash-md5" in s05
    assert '"/sys/kernel/board/boot_commit"' in commit_helper
    assert "#define EXIT_STAGED_ONLY             2" in commit_helper
    assert "patches+=(0072-esp32p4-bootflash.patch)" in build
    assert '"$patch_name" == 0072-esp32p4-bootflash.patch ||' in build
    # The everyday commands come from busybox-tools, not the main BusyBox.
    assert 'BR2_PACKAGE_BUSYBOX_TOOLS y' in build
    assert '"BR2_PACKAGE_BUSYBOX_TOOLS=y" \\' in build
    # #45: udhcpc has a dedicated minimal BusyBox; it ends the expected list.
    assert 'BR2_PACKAGE_BUSYBOX_UDHCPC y' in build
    assert '"BR2_PACKAGE_BUSYBOX_UDHCPC=y"; do' in build
    assert "*busybox-udhcpc ]] ||" in build
    assert "tools_bytes < 480 * 1024" in build
    tools_config = read(
        "linux/buildroot-external/package/busybox-tools/busybox-tools.config"
    )
    for applet in ("AWK", "LESS", "TOP", "FREE", "TAR", "WGET", "IP", "PGREP"):
        assert f"CONFIG_{applet}=y\n" in tools_config, applet
    assert "# CONFIG_SHELL_ASH is not set" in tools_config
    # Pico-style autorun (#34): S05 stages the drive's program, bootsync
    # starts it and restarts it only when the copy changed, always as m5.
    autorun = read("linux/m3-lab/rootfs-overlay/usr/lib/board/autorun.sh")
    assert "CONFIG_CHPST=y\n" in tools_config
    assert ". /usr/lib/board/autorun.sh" in bootsync
    assert ". /usr/lib/board/autorun.sh" in s05
    assert "if autorun_stage /boot; then" in s05
    assert 'if ! autorun_stage "$MNT_POINT"; then' in bootsync
    assert bootsync.count("autorun_apply") == 2
    assert "autorun_trim_log" in bootsync
    assert 'chpst -u "$AUTORUN_USER" -P -n 10' in autorun
    assert 'chpst -u "$AUTORUN_USER" kill' in autorun
    assert "AUTORUN_USER=m5\n" in autorun
    assert "for n in main.py main.sh main; do" in autorun
    # hush + uClibc glob() leave a glob unexpanded after a quoted "-".
    assert "for f in $AUTORUN_NEW/*.sh; do" in autorun
    assert '"$AUTORUN_NEW"/*' not in autorun
    assert '[ "$magic" != bFLT ]' in autorun
    assert "v=${v%%[!A-Za-z0-9._-]*}" in autorun
    # The main BusyBox find has no -type; a failed find hashed nothing, so
    # every program looked the same and a saved change never restarted it.
    assert "find -type" not in autorun and " -type " not in autorun
    assert "/usr/sbin/autorun" in read("linux/m3-lab/post-build.sh")
    # main.py needs time, socket, json, ...: the "minimal" MicroPython had
    # only os and sys.  The bigger build must still fit the 512 KB block.
    mpy = read("linux/buildroot-external/package/micropython-nommu/micropython-nommu.mk")
    assert "VARIANT=nommu" in mpy and "build-nommu/micropython" in mpy
    variant = read("linux/buildroot-external/package/micropython-nommu/variant/mpconfigvariant.h")
    assert "MICROPY_CONFIG_ROM_LEVEL_EXTRA_FEATURES" in variant
    assert "mpy_bss_end + mpy_stack < 496 * 1024" in build
    # Editing autorun= must not reload Wi-Fi.
    # #39: bootsync diffs config.txt per key and calls S40network apply.
    assert "net_changed_keys \"$STAGE/$name\" \"/tmp/$name\"" in bootsync
    # bootsync runs under umask 077; a network apply from it wrote resolv.conf
    # 0600, so m5 could not resolve names.  Its children get a login umask.
    assert "( umask 022; exec /etc/init.d/S40network apply $NET_KEYS )" in bootsync
    assert "/etc/init.d/S40network reload >/dev/null 2>&1 &" not in bootsync
    assert "\t\tumask 022\n" in autorun
    # The login message must not tell users to eject and reboot any more.
    motd = read("linux/m3-lab/rootfs-overlay/etc/motd")
    assert "No eject or reboot is needed" in motd
    assert "busybox-tools --list" in motd
    assert "autorun status" in motd
    assert max(len(line) for line in motd.splitlines()) <= 78
    # A reused Buildroot output must not keep a stale boot-commit helper.
    assert 'for pkg_dir in "$external_root"/package/*/; do' in build
    assert '"${pkg_name}-dirclean"' in build
    assert "CONFIG_ESP32P4_BOOTFLASH=y" in read("linux/linux.config")
    # Password and keys are applied live by bootsync and at boot by S05.
    assert ". /usr/lib/board/credentials.sh" in bootsync
    assert ". /usr/lib/board/credentials.sh" in s05

    # #37: root over SSH is key-only (-g kept, -w gone); a setuid su-only
    # BusyBox and root_password= cover su.  The image shadow stays locked.
    inetd = read("linux/m3-lab/rootfs-overlay/etc/inetd.conf")
    assert "dropbear -i -g -r" in inetd
    assert " -w " not in inetd
    credentials = read(
        "linux/m3-lab/rootfs-overlay/usr/lib/board/credentials.sh"
    )
    assert "install_root_keys" in credentials
    assert "chmod 700" in credentials and "chmod 600" in credentials
    assert "es_install_keys \"$1\" root /root 0:0" in credentials
    assert "ES_SSH_KEYS FAIL" in credentials
    assert "mke2fs -q -m 2 " in s05
    assert "apply_root_password" in credentials
    assert "root_password" in credentials
    assert "install_root_keys /boot/root_authorized_keys" in s05
    assert "apply_root_password /boot/credentials.txt" in s05
    assert "root_password=$rpw" in s05
    assert "install_root_keys \"$STAGE/root_authorized_keys\"" in bootsync
    assert "root_authorized_keys" in bootsync
    assert "apply_root_password \"$STAGE/credentials.txt\"" in bootsync
    # A key file deleted from the drive revokes only the keys it installed.
    assert ': > "/run/.es-keys-$2"' in credentials
    assert "es_install_keys \"$1\" m5 /home/m5 1000:1000" in credentials
    assert '[ -e "/run/.es-keys-$1" ] || return 0' in credentials
    assert "revoke_keys m5 /home/m5 authorized_keys" in bootsync
    assert "revoke_keys root /root root_authorized_keys" in bootsync
    su_pkg = read("linux/buildroot-external/package/busybox-su/busybox-su.mk")
    assert "4755" in su_pkg and "BUSYBOX_SU_PERMISSIONS" in su_pkg
    su_config = read(
        "linux/buildroot-external/package/busybox-su/busybox-su.config"
    )
    assert "CONFIG_SU=y\n" in su_config
    assert "CONFIG_FEATURE_SUID=y\n" in su_config
    assert "CONFIG_FEATURE_SU_SYSLOG=y\n" in su_config
    assert "CONFIG_FEATURE_SHADOWPASSWDS=y\n" in su_config
    su_patch = read(
        "linux/buildroot-external/package/busybox-su/"
        "0001-libbb-a-locked-password-never-matches.patch"
    )
    assert "if (pw_pass[0] == '!' || pw_pass[0] == '*')" in su_patch
    assert "# CONFIG_FEATURE_SU_CHECKS_SHELLS is not set" in su_config
    busybox_fragment = read("linux/m3-lab/busybox.fragment")
    assert "# CONFIG_SU is not set" in busybox_fragment
    assert "BR2_PACKAGE_BUSYBOX_SU" in build
    post_build = read("linux/m3-lab/post-build.sh")
    assert "root:!:" in post_build
    # Login records: S05 creates utmp/wtmp for Dropbear, busybox-tools
    # reads them, and Dropbear rotates wtmp on the /tmp ramdisk.
    assert "for f in /var/run/utmp /var/log/wtmp /var/log/wtmp.1; do" in s05
    assert 'chown root:utmp "$f" && chmod 664 "$f"' in s05
    for opt in ("FEATURE_UTMP", "FEATURE_WTMP", "WHO", "W", "USERS", "LAST"):
        assert f"CONFIG_{opt}=y\n" in tools_config, opt
    assert "usr/bin/who usr/bin/w usr/bin/users usr/bin/last; do" in build
    wtmp_patch = read("linux/m3/dropbear-patches/0011-wtmp-rotate.patch")
    assert "+#define WTMPX_ROTATE_SIZE (32 * 1024)" in wtmp_patch
    assert "+\t(void)flock(fd, LOCK_EX);\n+\twtmpx_rotate(fd);" in wtmp_patch
    assert '+\tif ((out = open(WTMPX_FILE ".1", O_WRONLY|O_TRUNC, 0)) < 0) {' in wtmp_patch
    assert "rename(" not in wtmp_patch
    assert '"${script_dir}/m3/dropbear-patches/"*.patch' in build
    assert "who w last" in motd
    assert "mount -t vfat" not in updater
    assert "BOOT_IMG" not in updater
    assert "boot-snap.img" not in network

    # #39: S40network apply KEY... exists; boot-only keys only log, unknown
    # keys take the full restart, and applies serialise through a mkdir lock
    # plus the pending file.  maxcpus= is read by nothing (#5), so it must
    # not claim to apply at the next boot.
    assert "apply)" in network and 'net_apply "$@"' in network
    assert "ssh_password_auth|sdio_mhz|watchdog|lp_core|lp_program|lp_period|deepsleep)" in network
    assert "ES_CONFIG: $k= changed; applies at the next boot" in network
    assert "ES_CONFIG: maxcpus= has no effect" in network
    assert "wifi_ssid|wifi_psk|wifi_pmf|ssid|wpa_supplicant.conf)" in network
    assert "has no targeted apply; restarting the network" in network
    assert "kill -HUP \"$p\"" in network
    assert "sig_if_running udhcpc USR2" in network
    assert "sig_if_running udhcpc USR1" in network
    # New Stamp-P4 config templates choose /27.  The optional
    # other-board header keeps its own defaults.
    for template in (s05, post_build):
        stamp_header = template.split("dev_hdr='# Stamp-P4 Boot", 1)[1].split("'", 1)[0]
        assert "wifi_ap_prefix=27" in stamp_header.splitlines()
        assert template.count("\nwifi_ap_prefix=27") == 1
    # Apply the selected prefix to the interface, DHCP and both status
    # paths.  The shell test exercises selection and recovery.
    ap = network.split("\nstart() {", 1)[1].split("# STA / managed", 1)[0]
    assert ap.index("ap_subnet\n") < ap.index(
        'ifconfig wlan0 192.168.4.1 netmask "$AP_MASK" up'
    ) < ap.index('respawn -- udhcpd -f -S "$AP_DHCP_CONF"')
    for status in ("AP_ACTIVE", "AP_DHCP_FAILED"):
        assert f'net_status "{status}" "192.168.4.1" "$AP_MASK"' in ap
    # A boot on a wrong PSK never started udhcpc: the HUP path that fixes the
    # PSK must start DHCP itself, not just signal a client that is not there.
    assert "if proc_running udhcpc; then" in network
    # Replacing Buildroot's S40network dropped its "ifup -a": lo is brought
    # up here or 127.0.0.1 does not exist.
    assert "ifconfig lo 127.0.0.1 netmask 255.0.0.0 up" in network
    assert "/run/.netapply.lock" in network
    assert "/run/.netapply.pending" in network
    assert 'mkdir "$NET_LOCK"' in network
    assert 'kill -0 "$p"' in network
    assert "net_reload_seq" in network
    # Country and delayed station leases must select config without regenerating WPA.
    assert "apply_country() {\n\tselect_cfg" in network
    assert "sync_time() {\n\tselect_cfg" in network
    assert "apply_country live" in network
    # A deleted hostname= falls back to the boot name.
    assert "read -r h < /etc/hostname" in network
    # #40: wait loops use the FIFO read -t, not an external sleep; the
    # udhcpc hook chain is sourced; the kernel modprobe helper is emptied.
    assert "sleep 1" not in network
    assert 'sleep "$t"' not in network
    assert 'read -r -t "$1" _' in network
    assert "net_tick 1" in network
    assert "echo > /proc/sys/kernel/modprobe" in network
    # #41: hush keeps "set -e" off after a skipped "a && b" / "a || b" and
    # applies it to while/until conditions and "! pipe" unless patched; the
    # patch is staged for every network image, and S40network does without
    # "set -e" so that a failed exec cannot stop a reload half-way.
    hush_patch = read(
        "linux/m2/busybox-patches/0001-hush-set-e-fixes.patch"
    )
    assert "+\t\tG.errexit_depth = sv_errexit_depth;\n" in hush_patch
    assert "+\t\t    rword == RES_WHILE || rword == RES_UNTIL ||\n" in hush_patch
    assert "+\t\t    IF_HAS_KEYWORDS(pi->pi_inverted ||)\n" in hush_patch
    assert '"${script_dir}/m2/busybox-patches/"*.patch' in build
    assert '"${global_patch_stage}/busybox/"' in build
    assert not re.search(r"^\s*set -[a-z]*e", network, re.M)
    udhcpc_script = read(
        "linux/m3-lab/rootfs-overlay/usr/share/udhcpc/default.script"
    )
    assert '. "${hook}"' in udhcpc_script
    assert '"${hook}" "$ACTION"' not in udhcpc_script
    udhcpc_hook = read(
        "linux/m3-lab/rootfs-overlay/usr/share/udhcpc/default.script.d/"
        "01status"
    )
    assert ". /usr/sbin/update-status" in udhcpc_hook
    assert "exit 0" not in udhcpc_hook
    assert "cat $TMPFILE" not in udhcpc_script
    # #40: /sys/kernel/board/nommu_pool comes from a new patch in the
    # series; the status tools read it with builtins and tolerate absence.
    pool_patch = read(
        "linux/kernel-patches/0076-nommu-pool-sysfs.patch"
    )
    for needle in (
        "nommu_pool",
        "sysfs_create_file",
        "largest_free",
        "alloc_fail",
        "fallback",
        "kobj",
        "device_initcall",
    ):
        assert needle in pool_patch, needle
    assert "patches+=(0076-nommu-pool-sysfs.patch)" in build
    info = read("linux/m3-lab/rootfs-overlay/usr/sbin/sysinfo")
    assert "/sys/kernel/board/nommu_pool" in info
    assert "pool_used=" in updater and "pool_largest_free=" in updater
    assert "pool_alloc_fail=" in updater
    # #40: a failed credentials/keys apply reports 1 so bootsync keeps the
    # old file and retries; installs rename over the live file.
    assert "cred_ok=0" in bootsync
    assert 'mv -f "$STAGE/credentials.txt" /tmp/credentials.txt' in bootsync
    assert "ES_CREDENTIALS FAIL" in credentials
    assert credentials.count("return 1") >= 4
    # The live shadow is swapped by umount+rename+rebind (or a builtin
    # write-through when the mount is busy), never a truncating cat.
    assert "umount /etc/shadow" in credentials
    assert "mount --bind /run/shadow /etc/shadow" in credentials
    assert ".authorized_keys.new" in credentials

    assert "*/gadget/lun*/file" in lun
    assert '"$dir/forced_eject"' in lun
    assert "> \"$dir/forced_eject\"" not in lun
    assert "flash is authoritative" in shim

    def define(source: str, name: str) -> int:
        match = re.search(
            rf"^#define\s+{name}\s+(?:UINT32_C\()?\s*(0x[0-9a-fA-F]+|[0-9]+)",
            source,
            re.MULTILINE,
        )
        assert match, f"missing {name}"
        return int(match.group(1), 0)

    shared = (
        ("BOOT_UPDATE_REQUEST_PA", "PSRAM_REQUEST_PHYS"),
        ("BOOT_IMAGE_BYTES", "IMAGE_BYTES"),
        ("BOOT_REQUEST_MAGIC", "REQUEST_MAGIC"),
        ("BOOT_REQUEST_VERSION", "REQUEST_VERSION"),
        ("BOOT_REQUEST_COMMIT", "REQUEST_COMMIT"),
    )
    for firmware_name, linux_name in shared:
        assert define(shim_contract, firmware_name) == define(commit_helper, linux_name)
    assert "#define BOOT_LOAD_PA 0x499c0000u" in shim
    assert define(commit_helper, "PSRAM_IMAGE_PHYS") == 0x499C0000
    assert "sizeof(struct boot_update_request) == 20" in shim
    assert "sizeof(struct commit_request) == 20" in commit_helper
    assert "request->commit = REQUEST_COMMIT" in commit_helper
    assert "write_boot_metadata" in shim
    assert "esp_partition_erase_range(slots[inactive_slot]" in shim
    assert "partition_crc32(slots[inactive_slot]" in shim

    # The kernel writer (0072) must produce what the shim validates.
    bootflash = "\n".join(
        line[1:]
        for line in read(
            "linux/kernel-patches/0072-esp32p4-bootflash.patch"
        ).splitlines()
        if line.startswith("+")
    )
    for firmware_name, kernel_name in (
        ("BOOT_UPDATE_REQUEST_PA", "BOOT_REQUEST_PA"),
        ("BOOT_IMAGE_BYTES", "BOOT_IMAGE_BYTES"),
        ("BOOT_REQUEST_MAGIC", "BOOT_REQUEST_MAGIC"),
        ("BOOT_REQUEST_VERSION", "BOOT_REQUEST_VERSION"),
        ("BOOT_REQUEST_COMMIT", "BOOT_REQUEST_COMMIT"),
        ("BOOT_META_MAGIC", "BOOT_META_MAGIC"),
        ("BOOT_META_VERSION", "BOOT_META_VERSION"),
        ("BOOT_META_COMMIT", "BOOT_META_COMMIT"),
    ):
        assert define(shim_contract, firmware_name) == define(bootflash, kernel_name)
    assert define(bootflash, "BOOT_IMAGE_PA") == 0x499C0000
    layout = (ROOT / "linux/boot-shim/partitions.csv").read_text(encoding="utf-8")
    for name, offset in (
        ("boot", "0xf40000"),
        ("boot_alt", "0xf80000"),
        ("bootmeta0", "0xfc0000"),
        ("bootmeta1", "0xfc1000"),
    ):
        assert re.search(rf"^{name},.*{offset}", layout, re.MULTILINE | re.IGNORECASE), name
    assert "slot_base[2] = { 0xf40000, 0xf80000 }" in bootflash
    assert "meta_base[2] = { 0xfc0000, 0xfc1000 }" in bootflash

    for expected in (
        "CONFIG_USB_GADGET=y",
        "CONFIG_USB_F_MASS_STORAGE=m",
        "CONFIG_USB_MASS_STORAGE=m",
        "CONFIG_BLK_DEV_LOOP=y",
        "CONFIG_VFAT_FS=y",
    ):
        assert expected in fragment

    print("PASS: boot configuration ownership and durability contract")


if __name__ == "__main__":
    main()
