#!/bin/sh
# Run this group of native service cases in a private root.
exec sh "$(dirname "$0")/network-wifi.sh" settings
