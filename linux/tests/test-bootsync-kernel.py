#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the config used by bootsyncd, including a reused Buildroot tree."""
from pathlib import Path
import subprocess
import tempfile
import unittest

LINUX = Path(__file__).resolve().parents[1]
BUILD = (LINUX / "build-m1.sh").read_text()


class KernelConfig(unittest.TestCase):
    def test_lab_features(self):
        self.assertIn("CONFIG_INOTIFY_USER=y",
                      (LINUX / "m3-lab/kernel.config.fragment").read_text().splitlines())
        self.assertIn("CONFIG_NET=y", (LINUX / "m2/kernel.config.fragment").read_text().splitlines())
        self.assertIn("CONFIG_SYSFS=y", (LINUX / "linux.config").read_text().splitlines())
        gate = BUILD.split("c68_fail_closed_after_linux() {", 1)[1].split("M3_LAB_GATE_FAIL", 1)[0]
        for feature in ("INOTIFY_USER", "NET", "SYSFS"):
            self.assertIn(f'"CONFIG_{feature}=y"', gate)

    def test_rebuild_on_config_or_patch_change(self):
        start = BUILD.index("kernel_patch_sum=")
        end = BUILD.index("kernel_patch_stamp=", start)
        probe = BUILD[start:end] + 'echo "$kernel_patch_sum"\n'
        with tempfile.TemporaryDirectory() as tmp:
            config = Path(tmp) / "linux.config"
            stage = Path(tmp) / "patches"
            stage.mkdir()
            patch = stage / "test.patch"

            def digest():
                cmd = 'kernel_config_fragment=$1; patch_stage=$2\n' + probe
                return subprocess.check_output(
                    ["bash", "-eu", "-o", "pipefail", "-c", cmd, "test", config, stage])

            config.write_text("# CONFIG_INOTIFY_USER is not set\n")
            patch.write_text("first")
            before = digest()
            self.assertEqual(before, digest())
            config.write_text("CONFIG_INOTIFY_USER=y\n")
            enabled = digest()
            self.assertNotEqual(before, enabled)
            patch.write_text("second")
            self.assertNotEqual(enabled, digest())


class BackingEvents(unittest.TestCase):
    def test_poll_contract(self):
        name = "0106-usb-backing-write-seq.patch"
        self.assertIn("patches+=(" + name + ")", BUILD)
        patch = (LINUX / "kernel-patches" / name).read_text()
        # Discard the removed lines and look at the resulting write/open/close paths.
        code = "\n".join(line[1:] for line in patch.splitlines() if line.startswith(("+", " ")))
        self.assertIn("module_param(write_seq, uint, 0444);", code)
        self.assertIn("module_param_cb(event_seq, &event_seq_ops, NULL, 0444);", code)
        self.assertIn("atomic_inc_return(&event_seq);", code)
        self.assertIn('sysfs_notify(&THIS_MODULE->mkobj.kobj, "parameters", "event_seq");', code)
        first, write, last = code.split("WRITE_ONCE(write_seq, write_seq + 1);")
        self.assertIn("mutex_lock(&backing_write_mutex);", first)
        self.assertIn("nwritten = kernel_write(", write)
        self.assertNotIn("fsg_backing_event();", write)
        self.assertIn("mutex_unlock(&backing_write_mutex);\n\t\tfsg_backing_event();", last)
        self.assertIn("curlun->filp = NULL;\n\t\tfsg_backing_event();", last)
        self.assertIn("curlun->num_sectors = num_sectors;\n\tfsg_backing_event();", last)
        self.assertEqual(last.count("fsg_backing_event();"), 3)


if __name__ == "__main__":
    unittest.main()
