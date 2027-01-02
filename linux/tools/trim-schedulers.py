#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Change the staged experiment fragment or verify Linux's resolved config."""
import argparse
from pathlib import Path


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("config", type=Path)
    ap.add_argument("choice", choices=("bfq", "kyber", "both"))
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args()
    lines = a.config.read_text().splitlines()
    keys = [key for option, key in (("bfq", "CONFIG_IOSCHED_BFQ"), ("kyber", "CONFIG_MQ_IOSCHED_KYBER"))
            if a.choice in ("both", option)]
    if a.check:
        for key in keys:
            if any(line.startswith(key + "=") for line in lines) or "# " + key + " is not set" not in lines:
                raise SystemExit(f"experiment blocked: {key} unresolved")
        if "CONFIG_MQ_IOSCHED_DEADLINE=y" not in lines:
            raise SystemExit("experiment blocked: deadline required")
    else:
        for key in keys:
            lines = [line for line in lines if not line.startswith(key+"=") and line != "# "+key+" is not set"]
            lines.append("# " + key + " is not set")
        a.config.write_text("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
