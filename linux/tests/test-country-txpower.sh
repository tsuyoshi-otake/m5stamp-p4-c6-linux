#!/bin/sh
# Test the target's country and power controls with a simulated radio.
exec "${PYTHON:-python3}" "$(dirname "$0")/radio-cases.py" Country
