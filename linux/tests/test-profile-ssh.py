#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the stored samples and reject misleading supervisor comparisons."""
import copy
from pathlib import Path
import sys
import unittest

tests = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(tests.parent / "tools/profile-ssh"))
from compare import compare
from report import parse, read


BOARD = "stamp"


class SupervisionSamples(unittest.TestCase):
    def setUp(self):
        self.before, self.after = (read(tests / "inetd-init" / f"samples-{version}.txt",
                                        BOARD, False, allow_probe_growth=True)
                                   for version in ("old", "new"))

    def test_matched_comparison(self):
        result = compare(self.before, self.after)
        for a, b in zip(result["old"], result["new"]):
            self.assertEqual(a["resident_processes"] - b["resident_processes"], 1)
            self.assertEqual(a["pool_KiB"] - b["pool_KiB"],
                             a["respawn_KiB"] + a["init_KiB"] - b["init_KiB"])

    def test_different_workload(self):
        for key, value in (("binary", "0" * 64), ("sources", ()), ("image", self.before[0]["image"])):
            runs = copy.deepcopy(self.after)
            runs[0][key] = value
            with self.assertRaises(ValueError):
                compare(self.before, runs)
        for name in ("(respawn)", "(inetd)", "(console-wait)"):
            runs = copy.deepcopy(self.after)
            runs[-1]["processes"]["9999"] = (name, 20480, 0, 0)
            with self.assertRaises(ValueError):
                compare(self.before, runs)

    def test_probe_accounting(self):
        raw = (tests / "inetd-init/samples-new.txt").read_text().split("IDLE_SAMPLE_COMPLETE")[0]
        for phase in ("before", "after"):
            for field in ("probe_vsize", "pool used", "used_without_probe"):
                marker = f"IDLE {phase} {field} "
                self.assertIn(marker, raw)
                with self.assertRaises(ValueError):
                    parse(raw.replace(marker, marker + "1", 1), BOARD, False, allow_probe_growth=True)


if __name__ == "__main__":
    unittest.main()
