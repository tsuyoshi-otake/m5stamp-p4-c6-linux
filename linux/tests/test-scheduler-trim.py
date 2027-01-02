#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
import subprocess as sp
import sys
import tempfile
from pathlib import Path

linux = Path(__file__).resolve().parents[1]
tool = linux / "tools/trim-schedulers.py"
with tempfile.TemporaryDirectory() as wd:
    cfg = Path(wd) / "kernel.config"
    for profile in ("bfq", "kyber", "both"):
        cfg.write_text("CONFIG_SMP=y\nCONFIG_IOSCHED_BFQ=y\nCONFIG_MQ_IOSCHED_KYBER=y\n"
                       "CONFIG_MQ_IOSCHED_DEADLINE=y\nCONFIG_INOTIFY_USER=y\n")
        cmd = [sys.executable, tool, cfg, profile]
        sp.run(cmd, check=True)
        expected = cfg.read_bytes()
        sp.run(cmd, check=True)
        assert expected == cfg.read_bytes()
        text = cfg.read_text()
        assert "CONFIG_SMP=y" in text and "CONFIG_INOTIFY_USER=y" in text
        assert ("CONFIG_IOSCHED_BFQ=y" in text) == (profile == "kyber")
        assert ("CONFIG_MQ_IOSCHED_KYBER=y" in text) == (profile == "bfq")
        sp.run(cmd + ["--check"], check=True)
        cfg.write_text(text.replace("CONFIG_MQ_IOSCHED_DEADLINE=y", ""))
        assert sp.run(cmd + ["--check"], stderr=sp.PIPE).returncode
