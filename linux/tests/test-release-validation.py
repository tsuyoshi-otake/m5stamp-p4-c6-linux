"""Exercise the release checker on a complete, board-specific manifest."""
import hashlib
import subprocess
import sys
import tempfile
from pathlib import Path

checker = Path(__file__).resolve().parents[1] / "tools/check-validated-hashes.py"
prefix = "m5stamp-p4-c6-linux-smp-v1.2.3"
suffixes = [".zip", "-16mb.bin", "-16mb.bin.gz", "-debug.tar.xz", "-legal-info.tar.gz"]
lines = [f"{hashlib.sha256(s.encode()).hexdigest()}  {prefix}{s}" for s in suffixes]

with tempfile.TemporaryDirectory() as work:
    sums = Path(work) / "SHA256SUMS.txt"
    record = Path(work) / "record.md"
    record.write_text("\n".join(lines) + "\n", encoding="utf-8")

    def check(rows, expected=False):
        sums.write_text("\n".join(rows) + "\n", encoding="ascii")
        result = subprocess.run(
            [sys.executable, str(checker), "--sums", str(sums), "--prefix", prefix,
             "--validation", str(record)], capture_output=True
        )
        assert (result.returncode == 0) == expected, (rows, result.stderr)

    check(lines, True)
    check([])
    check(lines[:-1])
    check(lines + lines[:1])
    check(lines + ["garbage"])
    check([lines[1][:64] + lines[0][64:]] + lines[1:])
    check([line.replace(prefix, "other-v1.2.3") for line in lines])
    check([line.replace("v1.2.3", "v1.2.4") for line in lines])
    check(lines + [lines[0] + ".extra"])
