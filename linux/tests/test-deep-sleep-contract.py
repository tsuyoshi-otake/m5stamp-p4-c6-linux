#!/usr/bin/env python3
"""Exercise the actual sleep request, reset notifier and shim checks on a host.

Only the board peripherals, clock and kernel services are mocked. No flash,
serial access or target headers beyond the in-tree mailbox definition.
"""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

linux = Path(__file__).resolve().parents[1]
src = linux / "boot-shim/main"
patch = (linux / "kernel-patches/0093-esp32p4-deep-sleep.patch").read_text()
driver = "\n".join(line[1:] for line in patch.splitlines() if line.startswith("+"))
shim = (src / "deep_sleep.c").read_text()
monitor = (src / "lp/lp_monitor.c").read_text()


def functions(text, names):
    """Top-level kernel and IDF function bodies end at an unindented brace."""
    out = []
    for name in names.split():
        match = re.search(r"^static [^\n;]*\b" + name + r"\([^;{]*\)\n\{.*?^\}",
                          text, re.M | re.S)
        assert match, name
        out.append(match[0])
    return "\n".join(out) + "\n"


def between(text, start, end):
    i = text.index(start)
    return text[i:text.index(end, i)]


defs = ("LP_MODE_ALWAYS LP_MODE_SLEEP LP_PERIOD_MAX_MS SLEEP_LP_PERIOD_DEF_MS "
        "SLEEP_TEMP_MIN_MC SLEEP_TEMP_MAX_MC WAKE_GPIO_MASK_STAMP_P4 WAKE_GPIO_MASK_TAB5 "
        "LP_VECTOR_BYTES LP_SHARED_BYTES SLEEP_REBOOT_TIMEOUT TSENS_MC_PER_STEP_X10")
code = "\n".join(l for l in (driver + "\n" + shim).splitlines()
                 if l.startswith("#define ") and l.split()[1] in defs.split()) + "\n"
code += between(driver, "static struct sleep_request pending;", "static void sleep_timeout_work")
code += functions(driver, "write_request invalidate_pending_request wake_gpio_mask parse_mc parse_gpios lp_sleep_ready control_store "
                  "program_write memory_write deep_sleep_store sleep_timeout_work sleep_reboot_notify")
code += between(shim, "static int32_t temp_base_mc;", "static uint32_t crc32_ieee")
code += functions(shim, "div_floor div_ceil sleep_prepare_cleanup temp_prepare lp_request_valid lp_user_start check_request")
code += monitor[monitor.index("volatile uint32_t low_raw;"):].replace("int main(void)", "int tick(void)")
test = (linux / "tests/deep-sleep-host.c").read_text()
code = test.replace("/* INSERT IMPLEMENTATION */", code)

with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp)
    source = path / "sleep.c"
    source.write_text(code, encoding="utf8")
    for board in ("stamp-p4", "tab5"):
        if shutil.which("cl") and not shutil.which("cc"):
            cmd = ["cl", "/nologo", "/std:c11", "/utf-8", f"/I{src}"]
            if board == "tab5":
                cmd.append("/DBOARD_TAB5")
            cmd.append("sleep.c")
            binary = path / "sleep.exe"
        else:
            cmd = ["cc", "-std=c11", "-O2", "-I", str(src)]
            if board == "tab5":
                cmd.append("-DBOARD_TAB5")
            cmd += ["sleep.c", "-o", "sleep"]
            binary = path / "sleep"
        subprocess.run(cmd, cwd=tmp, check=True)
        subprocess.run([str(binary)], cwd=tmp, check=True)
        print(f"PASS: sleep request, pending writes, expiry, GPIO and temperature ({board})")
