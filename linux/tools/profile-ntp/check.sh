#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
[ -e /disposable ] || exit 1
trap 'echo NET_DONE' EXIT
ifconfig lo 127.0.0.1 up || exit 1
/ntp-bench 20
echo NET_exit $?
