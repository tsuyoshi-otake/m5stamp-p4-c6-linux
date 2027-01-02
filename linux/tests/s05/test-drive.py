#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the real S05 drive state machine against an isolated fake handoff."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

STUB = r"""
#include "boot.h"
#include <assert.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *fault;
static int attached, mounts, hashes, commits;
#define test(s) (!strcmp(fault, s))

void boot_log(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	puts("");
}

int write_all(int fd, const void *buf, size_t n)
{
	return write(fd, buf, n) == (ssize_t)n ? 0 : -1;
}

int write_text(const char *path, const char *text, mode_t mode)
{
	if (test("nospace") && !strcmp(path, P("/run/.s05-marker"))) return -1;
	int fd = open(path, O_WRONLY|O_TRUNC|O_CREAT, mode);
	if (fd < 0) return -1;
	int bad = write_all(fd, text, strlen(text));
	return close(fd) || bad ? -1 : 0;
}

int copy_file(const char *src, const char *dst, mode_t mode)
{
	assert(!attached);
	if (test("copy")) return -1;
	FILE *f = fopen(src, "r");
	assert(f && fgetc(f) == 't');
	fclose(f);
	int fd = open(dst, O_CREAT|O_TRUNC|O_WRONLY, mode);
	assert(fd >= 0 && !write_all(fd, "t", 1) && !ftruncate(fd, 262144));
	return close(fd);
}

int board_reg(unsigned long address, unsigned *word, int writing)
{
	if (!test("update")) return -1;
	if (writing) {
		assert(address == 0x499bf010 && !*word);
		puts("cleared");
	} else *word = address == 0x499bf000 ? 0x45534243 : 0x4641494c;
	return 0;
}

int classify(char *word, size_t cap)
{
	snprintf(word, cap, "%s", getenv("CLASS"));
	return test("classify");
}

int __wrap_syncfs(int fd)
{
	assert(attached && fd >= 0);
	puts("sync");
	return test("sync");
}

int run_cmd(char *const args[], int in, int out, int err)
{
	(void)in; (void)out; (void)err;
	if (!strcmp(args[0], P("/bin/mount"))) {
		assert(!attached);
		if (!strcmp(args[1], "--bind")) {
			if (test("bind")) return 1;
			puts("fallback");
		} else {
			assert(!strcmp(args[5], P("/tmp/boot.img")));
			printf("mount-%d\n", ++mounts);
			if (test("mount") || test("bind") || (test("reset") && mounts == 2)) return 1;
		}
		attached = 1;
		return 0;
	}
	if (!strcmp(args[0], P("/bin/umount"))) {
		assert(attached);
		puts("unmount");
		if (test("unmount")) return 1;
		attached = 0;
		return 0;
	}
	assert(!attached && !strcmp(args[0], P("/usr/sbin/boot-commit")));
	assert(access(P("/run/.boot-nosave"), F_OK) < 0);
	assert(++commits == 1);
	puts("commit");
	if (test("commit")) return 1;
	if (test("staged") || test("missing-crc")) return 2;
	return 0;
}

int capture_cmd(char *const args[], char *buf, size_t cap)
{
	assert(!attached);
	if (!strcmp(args[0], P("/usr/sbin/boot-commit"))) {
		assert(!strcmp(args[1], "--pending"));
		snprintf(buf, cap, "%s", test("missing-crc") ? "none" : "012abcde\n");
		return 0;
	}
	/* Opaque tokens model md5sum output. Never hash or print real credentials. */
	assert(!strcmp(args[0], P("/usr/bin/md5sum")));
	assert(!strcmp(args[1], P("/tmp/boot.img")) && cap >= 40);
	int fd = open(args[1], O_RDONLY);
	char prefix;
	assert(fd >= 0 && read(fd, &prefix, 1) == 1);
	close(fd);
	memset(buf, test("changed") && commits ? 'c' : prefix, 32);
	strcpy(buf + 32, "  img\n");
	if (test("malformed")) buf[8] = ' ';
	return test("hash") && ++hashes == 2;
}

int main(int argc, char **argv)
{
	assert(argc == 3);
	fault = argv[1];
	int changed = atoi(argv[2]);
	int ready = open_drive();
	if (ready < 0) { puts("halt"); return 0; }
	assert(attached);
	if (changed && !test("same")) {
		int fd = open(P("/tmp/boot.img"), O_WRONLY);
		if (fd >= 0) { assert(!write_all(fd, "b", 1)); close(fd); }
	}
	if (test("stage")) boot_fail("stage failed");
	if (test("late")) assert(!write_text(P("/run/.boot-nosave"), "late\n", 0600));
	int offer = close_drive(ready, changed);
	if (!processed() && offer) puts("offer");
	return 0;
}
"""


def run(work, source):
    exe = work / "drive"
    stub = work / "stub.c"
    stub.write_text(STUB)
    subprocess.run([os.environ.get("HOSTCC", "cc"), "-D_GNU_SOURCE", '-DROOT="."',
                    "-Os", "-Wall", "-Wextra", "-Werror", "-std=gnu11",
                    "-I", str(source), str(source / "drive.c"), str(stub),
                    "-Wl,--wrap=syncfs", "-o", str(exe)], check=True)

    def check(fault="", state="ok", changed=True, reset=False):
        d = Path(tempfile.mkdtemp(dir=work))
        for folder in ("tmp", "boot", "run", "etc/board", "dev"):
            (d / folder).mkdir(parents=True)
        (d / "etc/board/boot-template.img").write_bytes(b"t" * 262144)
        if reset:
            (d / "boot/factory-reset.txt").touch()
        if fault == "probe":
            (d / "tmp/.classify_mnt").mkdir()
        with (d / "dev/mem").open("wb") as f:
            f.seek(0x499C0000)
            f.write(b"a" * (4096 if fault == "short" else 262144))
        p = subprocess.run([exe, fault, str(int(changed))], cwd=d,
                           env=dict(os.environ, CLASS=state), timeout=5,
                           check=True, text=True, capture_output=True)
        assert not (d / "run/.s05-marker").exists()
        assert not (d / "tmp/.s05-template").exists()
        if (d / "tmp/boot.img").exists():
            assert (d / "tmp/boot.img").stat().st_mode & 0o777 == 0o600
        return d, p.stdout

    d, log = check(changed=False)
    assert "offer" in log and "commit" not in log
    assert (d / "run/.boot-flash-md5").read_text() == "a" * 32 + "\n"
    assert (d / "run/.boot-processed").read_text() == "a" * 32 + "\n"
    assert (d / "run/.bootsync-seen").stat().st_mtime_ns == (d / "tmp/boot.img").stat().st_mtime_ns
    assert "commit" not in check("same")[1]
    for state in ("ok", "no-signature"):
        d, log = check(state=state)
        assert log.index("sync") < log.index("unmount") < log.index("commit") < log.index("offer")
        assert "saved to flash" in log and not (d / "run/.boot-nosave").exists()
        assert (d / "run/.boot-flash-md5").read_text() == "b" * 32 + "\n"
    for state in ("read-fail", "fat-fail", "mount-fail", "unexpected"):
        d, log = check(state=state)
        assert "commit" not in log and "saved to flash" not in log
        assert (d / "run/.boot-nosave").exists() and (d / "boot/NOT-SAVED.txt").exists()
    for fault in ("sync", "unmount", "mount", "bind", "probe", "short", "stage", "hash",
                  "commit", "changed", "malformed", "missing-crc", "copy", "reset"):
        d, log = check(fault, reset=fault in ("copy", "reset"))
        assert "offer" not in log and "saved to flash" not in log, (fault, log)
        assert (d / "run/.boot-nosave").exists(), (fault, log)
        if fault not in ("commit", "changed", "missing-crc"):
            assert "commit" not in log, (fault, log)
        if fault in ("sync", "unmount", "mount", "stage", "bind", "reset", "short"):
            assert "SYNC_UMOUNT OK" not in log
    d, log = check("nospace")
    assert "offer" not in log and "commit" not in log and (d / "run/.boot-nosave").is_file()
    assert "commit" not in check("late")[1]
    assert "commit" not in check("classify")[1]
    d, log = check("staged")
    assert "staged until software reboot" in log and "saved to flash" not in log
    assert (d / "run/.boot-staged").read_text() == "012abcde " + "b" * 32 + "\n"
    assert (d / "run/.boot-flash-md5").read_text() == "a" * 32 + "\n"
    d, log = check(reset=True)
    assert "ES_FACTORY_RESET" in log and "mount-2" in log and "offer" in log
    d, log = check("update")
    assert (d / "boot/UPDATE-FAILED.txt").exists() and "cleared" in log
    print("PASS: S05 image handoff, fallback, reset, sync, unmount and save gates")


with tempfile.TemporaryDirectory() as tmp:
    run(Path(tmp).resolve(), Path(sys.argv[1]).resolve())
