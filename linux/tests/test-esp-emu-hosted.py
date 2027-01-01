"""Integration check for the paired ESP emulators on a Linux runner."""
import concurrent.futures
import subprocess
import sys
import tempfile
from pathlib import Path


def test(board):
    with tempfile.TemporaryDirectory() as root:
        logs = Path(root)
        result = subprocess.run(
            [sys.executable, "tools/p4linux.py", board, "--mode", "sdio",
             "--cache", root, "--logs", root, "--timeout", "300"], timeout=800)
        if result.returncode:
            for path in sorted(logs.glob("*.log")):
                print(path.name)
                for line in path.read_text().splitlines():
                    if any(s in line.lower() for s in ("sdio", "mmc", "wlan0", "bridge cmd53", "esp_hosted",
                            "esp32_", "firmware version", "c6 ", "fw_main", "fw_cmd",
                            "error", "fail", "panic", "linux version", "~ #")):
                        print(line[:300])
        return result.returncode


with concurrent.futures.ThreadPoolExecutor(2) as pool:
    results = list(pool.map(test, ("stamp", "tab5")))
sys.exit(int(any(results)))
