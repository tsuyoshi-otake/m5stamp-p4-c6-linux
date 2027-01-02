#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Native S05 credential tests in an isolated tree. No real accounts or mounts."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

SRC = Path(sys.argv[1]).resolve()
TAB5 = int(sys.argv[2])
assert TAB5 in (0, 1)

HARNESS = r"""
#include "boot.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/random.h>
#include <unistd.h>
void boot_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    puts("");
}
int write_all(int fd, const void *data, size_t size)
{
    if (getenv("full")) { errno = ENOSPC; return -1; }
    return write(fd, data, size) == (ssize_t)size ? 0 : -1;
}
int write_text(const char *path, const char *text, mode_t mode)
{
    int fd = open(path, O_WRONLY|O_CREAT|O_TRUNC, mode);
    if (fd < 0) return -1;
    int bad = write_all(fd, text, strlen(text));
    return close(fd) || bad;
}
int __wrap_mount(const char *src, const char *dst, const char *fs,
                 unsigned long flags, const void *data)
{
    assert(!strcmp(src, P("/run/shadow")) && !strcmp(dst, P("/etc/shadow")));
    assert(!fs && !data && flags == MS_BIND);
    return getenv("bindfail") ? -1 : 0;
}
int __wrap_fchown(int fd, uid_t uid, gid_t gid)
{
    assert(fd >= 0 && uid == gid && (uid == 1000 || uid == 0));
    printf("owner %u\n", uid);
    return 0;
}
ssize_t __wrap_getrandom(void *buf, size_t n, unsigned flags)
{
    static unsigned char next;
    assert(flags == GRND_NONBLOCK);
    if (getenv("noentropy")) { errno = EIO; return -1; }
    if (n > 7) n = 7;
    for (size_t i = 0; i < n; ++i) ((unsigned char *)buf)[i] = next++;
    return n;
}
int capture_input(char *const argv[], int in, char *out, size_t cap)
{
    assert(!strcmp(argv[0], P("/usr/bin/cryptpw")) && !strcmp(argv[1], "-m"));
    assert(!strcmp(argv[2], "sha512") && !argv[3]);
    char buf[68];
    ssize_t n = read(in, buf, sizeof(buf));
    assert(n >= 9 && n <= 65 && buf[n-1] == '\n');
    if (getenv("cryptfail")) return 1;
    snprintf(out, cap, "$6$fake\n");
    return 0;
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    if (!strcmp(argv[1],"apply")) { apply_accounts(); return 0; }
    if (init_defaults()) return 2;
    int rc = init_credentials();
    return rc < 0 ? 2 : rc;
}
"""


def main(base):
    (base / "test.c").write_text(HARNESS)
    exe = base / "test"
    root = base / "test root"
    for name in ("boot", "etc/board", "run", "proc", "home/m5", "root"):
        (root / name).mkdir(parents=True, exist_ok=True)
    subprocess.run([os.environ.get("HOSTCC", "cc"), "-D_GNU_SOURCE", "-std=gnu11", "-Os",
                    "-Wall", "-Wextra", "-Werror", f'-DROOT="{root}"', f"-DM5_TAB5={TAB5}",
                    "-Wl,--wrap=mount,--wrap=fchown,--wrap=getrandom", f"-I{SRC}",
                    str(base / "test.c"), *sorted(SRC.glob("auth*.c")), "-o", exe], check=True)
    boot, run = root / "boot", root / "run"
    creds, conf, wifi = boot / "credentials.txt", boot / "config.txt", boot / "wpa_supplicant.conf"
    (root / "proc/cmdline").write_text("console=ttyS0\n")
    (root / "etc/board/wpa_supplicant.conf").write_text(
        'network={\n\tssid="m5"\n\tpsk="m5stamp-p4-c6"\n}\n')
    if TAB5:
        (root / "etc/board/default-hostname").write_text("tab5\n")
    initial = b"root:!:0::::::\nother:*:0::::::\nm5:!:0::::::\n"
    (root / "etc/shadow").write_bytes(initial)

    def check(rc, verb="init", **env):
        p = subprocess.run([exe, verb], capture_output=True, timeout=6, env=env)
        assert p.returncode == rc, p.returncode
        assert (root / "etc/shadow").read_bytes() == initial
        assert not list(boot.glob(".*.tmp")) and not (run / "shadow.new").exists()
        if creds.is_file():
            for line in creds.read_bytes().splitlines():
                key, _, value = line.partition(b"=")
                if key in (b"password", b"root_password", b"psk") and value:
                    assert value not in p.stdout + p.stderr
        return p.stdout

    (boot / "status.txt").touch()
    check(2, noentropy="1")
    assert not creds.exists()
    assert b"ES_CREDENTIALS NEW" in check(1)
    assert (run / ".es-creds-new").exists() == bool(TAB5)
    assert not (boot / "status.txt").exists()
    assert ("hostname=tab5" if TAB5 else "hostname=stamp-p4") in conf.read_text()
    assert "wifi_ap_prefix=27" in conf.read_text()
    vals = dict(row.split("=", 1) for row in creds.read_text().splitlines() if not row.startswith("#"))
    for k in ("password", "root_password", "psk"):
        assert re.fullmatch(r"[A-HJ-NP-Za-km-z2-9]{12}", vals[k])
    assert vals["ssid"] == "m5-" + vals["device_id"]
    assert vals["ssid"] in wifi.read_text() and vals["psk"] in wifi.read_text()
    before = {f: (f.read_bytes(), f.stat().st_mtime_ns) for f in boot.iterdir()}
    (run / ".es-creds-new").unlink(missing_ok=True)
    check(0, noentropy="1")
    assert not (run / ".es-creds-new").exists()
    assert before == {f: (f.read_bytes(), f.stat().st_mtime_ns) for f in boot.iterdir()}

    for key in ("authorized_keys", "root_authorized_keys"):
        (boot / key).write_bytes(b"\xef\xbb\xbf# test\r\n \t\r\n  first\r\nsecond")
    out = check(0, "apply")
    assert out.count(b"password applied") == 2 and b"owner 1000" in out and b"owner 0\n" in out
    shadow = run / "shadow"
    assert shadow.read_bytes() == initial.replace(b":!:", b":$6$fake:")
    assert shadow.stat().st_mode & 0o777 == 0o600
    for home in (root / "home/m5", root / "root"):
        keys = home / ".ssh/authorized_keys"
        assert keys.read_bytes() == b"  first\nsecond\n"
        assert keys.parent.stat().st_mode & 0o777 == 0o700
        assert keys.stat().st_mode & 0o777 == 0o600
    check(0, "apply", full="1")
    assert not (root / "home/m5/.ssh/authorized_keys").exists()
    assert shadow.read_bytes() == initial.replace(b":!:", b":$6$fake:")
    shadow.unlink()
    for failure in ("bindfail", "cryptfail"):
        assert b"ES_CREDENTIALS FAIL" in check(0, "apply", **{failure: "1"})
        assert not shadow.exists()

    custom = b'network={\nssid="custom"\n}\n'
    wifi.write_bytes(custom)
    creds.unlink()
    check(1)
    assert wifi.read_bytes() == custom and b"\npsk=" not in creds.read_bytes()
    old = b"\xef\xbb\xbfpassword=test-fixture\r\ndevice_id=FFFF"
    creds.write_bytes(old)
    check(1)
    assert creds.read_bytes().startswith(old + b"\nroot_password=")
    check(0, noentropy="1")
    assert wifi.read_bytes() == custom
    assert check(0, "apply").count(b"password applied") == 2

    creds.unlink()
    wifi.unlink()
    data = b"\xef\xbb\xbfchannel=11\r\nhostname=kept"
    conf.write_bytes(data)
    check(1)
    assert conf.read_bytes() == data
    print("PASS: S05 defaults, entropy, upgrade, accounts, keys, failure cleanup")


with tempfile.TemporaryDirectory() as work:
    main(Path(work))
