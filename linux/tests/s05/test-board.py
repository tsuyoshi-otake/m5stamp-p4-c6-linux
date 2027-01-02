#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run native S05 board code against a private directory and mocked syscalls."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

SRC = Path(sys.argv[1]).resolve()
BOARD = int(sys.argv[2])
assert BOARD in (0, 1)

MOCKS = r'''
#include "boot.h"
#include <assert.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

_Static_assert(sizeof(ROOT) > 1, "sandbox prefix required");
void boot_log(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
}
int write_all(int fd, const void *data, size_t n)
{
	return write(fd, data, n) == (ssize_t)n ? 0 : -1;
}
int write_text(const char *path, const char *s, mode_t mode)
{
	int fd = open(path, O_WRONLY|O_CREAT|O_TRUNC, mode);
	if (fd < 0) return -1;
	int bad = write_all(fd, s, strlen(s));
	return close(fd) || bad;
}
int run_cmd(char *const args[], int in, int out, int err)
{
	(void)in; (void)out; (void)err;
	for (int i = 0; args[i]; i++) printf("[%s]", args[i]);
	puts("");
	return strstr(args[0], "mke2fs") && getenv("NO_EXT2");
}
int capture_cmd(char *const args[], char *buf, size_t cap)
{
	assert(!strcmp(args[0], P("/usr/sbin/usb-lun")));
	snprintf(buf, cap, "%s\n", getenv("UNVERIFIED") ? "unknown" : "host-owned");
	return 0;
}
int mock_mount(const char *from, const char *to, const char *fs, unsigned long flags, const void *data)
{
	(void)from; (void)data;
	assert(!strncmp(to, ROOT, strlen(ROOT)));
	printf("mount %s %s\n", flags & MS_BIND ? "bind" : fs, to);
	return 0;
}
int mock_clock_gettime(clockid_t id, struct timespec *now)
{
	assert(id == CLOCK_REALTIME);
	now->tv_sec = getenv("RTC") ? 1900000000 : 0;
	now->tv_nsec = 0;
	return 0;
}
int mock_clock_settime(clockid_t id, const struct timespec *now)
{
	assert(id == CLOCK_REALTIME);
	printf("clock %ld\n", (long)now->tv_sec);
	return 0;
}
int mock_chown(const char *path, uid_t u, gid_t g)
{
	(void)u; (void)g;
	assert(!strncmp(path, ROOT, strlen(ROOT)));
	return 0;
}
int mock_lchown(const char *path, uid_t u, gid_t g) { return mock_chown(path, u, g); }
int mock_fchown(int fd, uid_t u, gid_t g) { (void)fd; (void)u; (void)g; return 0; }

int main(int argc, char **argv)
{
	assert(argc == 2);
	if (!strcmp(argv[1], "ram")) return setup_ram();
	if (!strcmp(argv[1], "programs")) { start_programs(); wake_setup(); return 0; }
	if (!strcmp(argv[1], "usb") || !strcmp(argv[1], "busy")) {
		finish_board(!strcmp(argv[1], "usb"));
		return 0;
	}
	return 1;
}
'''


def exercise(root):
    source = root / "sandbox.c"
    binary = root / "board"
    source.write_text(MOCKS)
    mocks = ("mount", "clock_gettime", "clock_settime", "chown", "lchown", "fchown")
    subprocess.run([os.environ.get("HOSTCC", "cc"), "-D_GNU_SOURCE", "-std=gnu11", "-Os",
                    "-Wall", "-Wextra", "-Werror", f'-DROOT="{root}"', f"-DM5_TAB5={BOARD}",
                    *(f"-D{x}=mock_{x}" for x in mocks), "-I", SRC, source, SRC / "board.c",
                    SRC / "board-files.c", "-o", binary], check=True)

    def put(path, data=b""):
        file = root / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_bytes(data)
        return file

    def check(action, **extra):
        return subprocess.check_output([binary, action], text=True, timeout=5, env=extra)

    for d in ["var/lib", "var/log", "var/run", "boot", "home/m5", "root", "dev"]:
        (root / d).mkdir(parents=True, exist_ok=True)
    (root / "var/lib/misc").symlink_to("../../tmp")
    put("root/.profile", b"example\n")
    put("etc/build-info", b"build_date=2026-01-02T04:05:06Z\nbuild_date=2027-01-02T00:00:00Z\n")
    if BOARD:
        put("etc/board/default-hostname", b"tab5\n")
    reserve = put("proc/sys/vm/min_free_kbytes")
    scale = put("proc/sys/vm/watermark_scale_factor")
    ahead = put("sys/class/bdi/31:0/read_ahead_kb")
    put("proc/self/mountinfo", b"1 2 31:0 / / ro - squashfs /dev/root ro\n")
    out = check("ram")
    assert "ES_TMPFS OK" in out and out.count("ES_OVERLAY OK") == 3
    assert "clock 1767326706\n" in out
    assert reserve.read_bytes() == (b"640\n" if BOARD else b"1024\n")
    assert scale.read_bytes() == (b"240\n" if BOARD else b"")
    assert ahead.read_bytes() == (b"0\n" if BOARD else b"")
    assert os.readlink(root / "tmp/rw/var/lib/misc") == "../../tmp"
    assert (root / "tmp/rw/root/.profile").read_bytes() == b"example\n"
    assert (root / "var/log/wtmp.1").stat().st_mode & 0o777 == 0o664
    shutil.rmtree(root / "tmp/rw")
    scale.unlink()
    out = check("ram", NO_EXT2="1", RTC="1")
    assert "mount tmpfs " in out and "clock " not in out
    assert reserve.read_bytes() == (b"768\n" if BOARD else b"1024\n")

    config = put("tmp/config.txt", b"\xef\xbb\xbf lp_program = counter bin \r\n"
                 b"lp_period=08s\nlp_period=1s\n\xef\xbb\xbflp_core=off\nlp_core=sleep\n"
                 b"autorun=foo.sh # custom\nattributes=no\nautorun_restart=yes\ndeepsleep=no")
    put("boot/counter bin", b"\0abc")
    put("boot/foo.sh", b"test\r\n")
    put("boot/main.py", b"pass\n")
    put("boot/lib/pkg/source.py", b"x\n")
    put("boot/nocopy.txt")
    control = put("sys/kernel/board/lp_core/control")
    program = put("sys/kernel/board/lp_core/program")
    put("sys/kernel/board/lp_core/memory")
    wake = put("sys/kernel/board/wake_info", b"wake_reason=timer\nbutton=0\n")
    deep = put("sys/kernel/board/deep_sleep")
    memory = put("sys/kernel/board/sleep_memory")
    out = check("programs")
    assert "ES_AUTORUN STAGED" in out and "ES_WAKE: deepsleep=no" in out
    assert control.read_bytes() == b"start mode=sleep period_ms=8000\n"
    assert program.read_bytes() == b"\0abc"
    stage = root / "run/.autorun-new"
    assert (stage / ".autorun").read_bytes() == b"mode=foo.sh restart=1\n"
    assert (stage / "foo.sh").read_bytes() == b"test\n"
    assert (stage / "lib/pkg/source.py").read_bytes() == b"x\n"
    assert not (stage / "nocopy.txt").exists()
    shutil.rmtree(stage)
    config.write_bytes(b"autorun=off\nautorun_restart=disabled\nlp_core=off\ndeepsleep=yes\ndeepsleep=no\n")
    wake.write_bytes(b"wake_reason=reset\nbutton=1\n")
    assert "BOOT held" in check("programs")
    assert control.read_bytes().startswith(b"start") and (root / "run/.autorun-hold").exists()
    assert deep.stat().st_mode & 0o777 == 0o660 and not (stage / "main.py").exists()
    shutil.rmtree(stage)
    wake.write_bytes(b"button=0\n")
    config.write_bytes(b"lp_program=counter bin\nlp_period=500000000h\n")
    assert "ES_LP FAIL" in check("programs")
    shutil.rmtree(stage)
    # Match the initial 0600 kernel modes, including when LP hardware is
    # absent. These are plain files in the temporary tree, never host sysfs.
    put("boot/lp.bin", b"default")
    for text, command, image in [
        ("\ufeff lp_core\t= off \r\nlp_core=always", "stop", b""),
        ("\ufeff\tlp_period = 08s \r\nlp_period=1s", "start mode=always period_ms=8000", b"default"),
        ("\ufefflp_program=counter bin", "start mode=always period_ms=1000", b"\0abc"),
        ("#lp_core=off\n\ufefflp_core=off\nlp_core=sleep", "start mode=sleep period_ms=1000", b"default"),
    ]:
        config.write_bytes(text.encode())
        control.write_bytes(b"")
        program.write_bytes(b"")
        check("programs")
        assert control.read_bytes() == command.encode() + b"\n"
        assert program.read_bytes() == image
        shutil.rmtree(stage)
    control.unlink()
    for text, permissions in [
        ("\ufeff\tdeepsleep = no \r\n", 0o600),
        ("\ufeffdeepsleep=yes\r\ndeepsleep=no", 0o660),
        ("\ufeffdeepsleep=no\r\ndeepsleep=yes", 0o600),
        ("\ufeffdeepsleep=nope\ndeepsleep=yes", 0o600),
        ("#deepsleep=no\n\ufeffdeepsleep=no\ndeepsleep_x=no", 0o660),
        ("deepsleep=\ndeepsleep=yes", 0o600),
        (None, 0o660),
    ]:
        if text is None:
            config.unlink()
        else:
            config.write_bytes(text.encode())
        for attr in (deep, memory):
            attr.chmod(0o600)
        out = check("programs")
        if text and "nope" in text:
            assert "invalid deepsleep=nope" in out
        for attr in (deep, memory):
            assert attr.stat().st_mode & 0o777 == permissions, (text, attr)
        shutil.rmtree(stage)
    (root / "boot/lib/link").symlink_to("missing")
    assert "ES_AUTORUN FAIL" in check("programs") and not stage.exists()

    assert "ES_USB_GADGET SKIP" in check("usb")
    put("sys/class/udc/dummy/state")
    put("tmp/boot.img")
    put("tmp/credentials.txt", b"device_id=AF34\n")
    assert "modprobe" not in check("busy")
    out = check("usb", UNVERIFIED="1")
    assert "[iSerialNumber=STAMP_P4AF34]" in out and "no verified backing" in out
    assert "ES_USB_GADGET ATTACH" not in out
    put("sys/class/net/wlan0/address", b"00:12:34:56:78:90\n")
    assert "[iSerialNumber=001234567890]" in check("usb", UNVERIFIED="1")


with tempfile.TemporaryDirectory() as name:
    exercise(Path(name))
print("PASS: S05 RAM setup, overlays, RTC, LP, wake, autorun and USB gates")
