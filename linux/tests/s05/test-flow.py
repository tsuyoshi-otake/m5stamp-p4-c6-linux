#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run the S05 entry point with all board, storage and account actions mocked."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


MOCKS = r"""
#include "boot.h"
#include <stdio.h>
#include <stdlib.h>

static int event(const char *name, const char *key, int normal)
{
    const char *value = getenv(key);
    puts(name);
    return value ? atoi(value) : normal;
}

void boot_log(const char *fmt, ...) { (void)fmt; puts("log"); }
void boot_fail(const char *why) { puts(why && *why ? "nosave" : "no-reason"); }
int setup_ram(void) { return event("ram", "TEST_RAM", 0); }
int open_drive(void) { return event("open", "TEST_OPEN", 1); }
int init_defaults(void) { return event("defaults", "TEST_DEFAULTS", 0); }
int init_credentials(void) { return event("credentials", "TEST_CREDS", 0); }
int stage_files(void) { return event("stage", "TEST_STAGE", 0); }
void apply_accounts(void) { puts("accounts"); }
void start_programs(void) { puts("programs"); }
int close_drive(int ready, int modified)
{
    printf("close(%d,%d)\n", ready, modified);
    return ready && !getenv("TEST_CLOSE_FAIL");
}
void wake_setup(void) { puts("wake"); }
int processed(void) { return event("processed", "TEST_PROCESSED", 0); }
void finish_board(int ready) { printf("finish(%d)\n", ready); }
"""


def main(base, src):
    mocks = base / "mocks.c"
    mocks.write_text(MOCKS)
    exe = base / "flow"
    subprocess.run([os.environ.get("HOSTCC", "cc"), "-std=gnu11", "-Wall", "-Wextra",
                    "-Werror", "-Os", f"-I{src}", f'-DROOT="{base}"',
                    src / "main.c", mocks, "-o", exe], check=True)

    def check(events, rc=0, args=("start",), **settings):
        env = {k: v for k, v in os.environ.items() if not k.startswith("TEST_")}
        env.update({"TEST_" + k: str(v) for k, v in settings.items()})
        p = subprocess.run([exe, *args], cwd=base, env=env, text=True,
                           capture_output=True, timeout=5)
        assert (p.returncode, p.stdout.splitlines()) == (rc, events.split()), (
            args, settings, p.returncode, p.stdout, p.stderr)
        if events:
            assert not p.stderr, p.stderr
        else:
            assert "Usage:" in p.stderr, p.stderr

    init = "ram open defaults credentials"
    staged = init + " stage accounts programs"
    publish = " wake processed finish(1)"
    for args in [(), ("",), ("start",)]:
        check(staged + " close(1,0)" + publish, args=args)
    check("", 1, args=("stop",))
    check(staged + " close(1,1)" + publish, CREDS=1)
    check("ram log", 1, RAM=-1)
    check("ram open nosave", 1, OPEN=-1)
    check("ram open defaults nosave close(0,0)", 1, DEFAULTS=-1)
    check(init + " nosave close(0,0)", 1, CREDS=-1)
    # A failed batch must not activate accounts, start programs or save changes.
    check(init + " stage nosave close(0,0)", 1, CREDS=1, STAGE=-1)
    # A fallback, failed unmount or failed marker must never grant USB access.
    check(staged + " close(0,1) wake finish(0)", OPEN=0, CREDS=1)
    check(staged + " close(1,1) wake finish(0)", CLOSE_FAIL=1, CREDS=1)
    check(staged + " close(1,0) wake processed nosave finish(0)", PROCESSED=-1)
    print("PASS: S05 entry point, boot order, initialization, rollback and USB gating")


with tempfile.TemporaryDirectory() as tmp:
    main(Path(tmp), Path(sys.argv[1]).resolve())
