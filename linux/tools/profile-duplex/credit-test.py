#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the optional patch against an already staged, uninstrumented driver."""
from pathlib import Path
import subprocess as sp
import sys
import tempfile

source = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as wd:
    out = Path(wd)
    with Path(__file__).with_name("credit.patch").open() as patch:
        sp.run(["patch", "--batch", "-F0", "-o", out/"patched.c", source],
               stdin=patch, check=True, cwd=wd)
    result = (out/"patched.c").read_text()
    body = result[result.index("/* Test-only counters for #102."):result.index("static int tx_process(void *data)\n{")]
    (out/"check.c").write_text("""
#include <assert.h>
typedef unsigned int u32;
typedef unsigned char u8;
static struct esp_sdio_context { int unused; } sdio_context;
#define MAX_WRITE_RETRIES 50
#define ACQUIRE_LOCK 1
#define WRITE_ONCE(x,v) ((x)=(v))
#define READ_ONCE(x) (x)
#define module_param(name, type, mode) _Static_assert((mode) == 0444, "not read-only")
#define esp_info(...) ((void)0)
static unsigned slept, errors, credit;
static void usleep_range(unsigned a, unsigned b) { assert(a == 100 && b == 200); slept++; }
static int esp_slave_get_tx_buffer_num(struct esp_sdio_context *ctx, u32 *p, int lock)
{
    assert(ctx == &sdio_context && lock == ACQUIRE_LOCK);
    if (errors) { errors--; return -1; }
    *p = credit;
    return 0;
}
""" + body + """
int main(void)
{
    assert(!is_sdio_write_buffer_available(1));
    assert(slept == 50 && es_tx_waits == 50 && es_tx_no_credit == 1 && !es_tx_read_errors);
    errors = 3;
    credit = 1;
    assert(is_sdio_write_buffer_available(1));
    assert(slept == 53 && es_tx_waits == 53 && es_tx_no_credit == 1 && es_tx_read_errors == 3);
    assert(is_sdio_write_buffer_available(1));
    assert(slept == 53 && es_tx_waits == 53);
}
""")
    sp.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "check.c", "-o", "check"],
           cwd=wd, check=True)
    sp.run([out/"check"], check=True)
print("PASS credit waits, exhausted credits and transient token read failure")
