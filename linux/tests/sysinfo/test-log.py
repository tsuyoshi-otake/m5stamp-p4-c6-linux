#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise sysinfo's recent dmesg view with synthetic records only."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


WRAPPER = r"""
#include "info.h"
#include <assert.h>
#include <stdio.h>

static int calls;
static const char *mode;

/* Only log.c calls this wrapper. No real kernel log access, even on failure. */
long __wrap_call6(long nr, long a, long b, long c, long d, long e, long f)
{
    assert(nr==__NR_syslog && a==3 && b==(long)scratch);
    assert(c==sizeof(scratch) && !d && !e && !f);
    ++calls;
    if (eq(mode,"retry") && calls==1) return -EINTR;
    if (eq(mode,"denied")) return -EACCES;
    if (eq(mode,"restricted")) return -EPERM;
    if (eq(mode,"unsupported")) return -ENOSYS;
    if (eq(mode,"invalid")) return c+1;
    return fread(scratch,1,c,stdin);
}

int main(int argc, char **argv)
{
    assert(argc==2);
    mode=argv[1];
    recent();
    flush();
    assert(calls==(eq(mode,"retry") ? 2 : 1));
    return 0;
}
"""


def main(base, src):
    (base / "wrapper.c").write_text(WRAPPER)
    exe = base / "test"
    subprocess.run([os.environ.get("HOSTCC", "cc"), "-D_GNU_SOURCE",
                    "-std=gnu11", "-Os", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                    f"-I{src}", src / "io.c", src / "log.c", base / "wrapper.c",
                    "-Wl,--wrap=call6", "-o", exe], check=True)

    def check(raw, expected, mode="ok"):
        assert len(raw) <= 8192
        result = subprocess.run([exe, mode], input=raw, capture_output=True, timeout=5)
        assert result.returncode == 0 and not result.stderr, result.stderr
        assert result.stdout == expected, (mode, len(raw), result.stdout, expected)

    for mode in ("denied", "restricted", "unsupported", "invalid"):
        check(b"<6>example\n", b"", mode)
    check(b"", b"")
    check(b"<6>[ 1.000] boot\n", b"[ 1.000] boot\n", "retry")
    check(b"<6>partial", b"partial\n")
    check(b"<3>\n\n<11>a <7> b\r\n<4><6>c\x00d\n", b"\n\na <7> b\r\nc\x00d\n")
    check(b"<2>ok\n<unfinished", b"ok\n")
    check(b"<7>" + b"x"*8189, b"x"*8189 + b"\n")
    check(b"\n"*8192, b"\n"*15)
    for n in (1, 14, 15, 16, 30, 31, 301):
        lines = [f"log {i}".encode() for i in range(n)]
        raw = b"\n".join(b"<6>" + line for line in lines)
        expected = b"\n".join(lines[-15:]) + b"\n"
        check(raw, expected)
        check(raw + b"\n", expected)
    check(b"<6>" + b"y"*8000 + b"\n" + b"<5>z\n"*15, b"z\n"*15)
    print("PASS sysinfo recent log (mock READ_ALL, permissions, wrapping, byte boundaries)")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(tmp), Path(sys.argv[1]).resolve())
