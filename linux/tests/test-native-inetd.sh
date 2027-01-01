#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the actual listener on unprivileged loopback ports. The handler
# is a local stand-in and no SSH client, user account or key is needed.
set -eu
linux=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
src=$linux/buildroot-external/package/lab-services/src/inetd.c
conf=$linux/m3-lab/rootfs-overlay/etc/inetd.conf
"${CC:-cc}" -std=gnu11 -D_GNU_SOURCE -Os -Wall -Wextra -Werror \
    -DINETD_TEST -DTEST_PROGRAM="\"$tmp/handler\"" -o "$tmp/inetd" "$src"
cat > "$tmp/handler" <<'HANDLER'
#!/bin/sh
printf '%s\n' "$*"
read -r text || exit 1
printf 'echo=%s\n' "$text" >&2
HANDLER
chmod +x "$tmp/handler"
"${PYTHON:-python3}" - "$tmp" "$conf" <<'PY'
from pathlib import Path
import os, signal, socket, subprocess, sys, time

here, template = map(Path, sys.argv[1:])
config = here / 'inetd.conf'
program = here / 'inetd'
host = '127.0.0.1'
rule = template.read_text()
assert rule.count('22 stream tcp nowait.20 root') == 1

def free_port():
    with socket.socket() as listener:
        listener.bind((host, 0))
        return listener.getsockname()[1]

def write(rule, port):
    config.write_text(rule.replace('22 stream', f'{port} stream'))

def connect(p, port):
    for _ in range(300):
        assert p.poll() is None, p.returncode
        try:
            return socket.create_connection((host, port), timeout=2)
        except ConnectionRefusedError:
            time.sleep(.01)
    raise AssertionError('listener never started')

def expect_session(sock, key_only=False):
    line = b'-u /usr/sbin/dropbear ' + (b'-s ' if key_only else b'')
    line += b'-i -g -r /run/dropbear_ed25519_host_key\n'
    with sock.makefile('rb') as file:
        assert file.readline() == line
        sock.sendall(b'input\n')
        assert file.readline() == b'echo=input\n'
        assert not file.read()

cmd = [program, '-f', '-R', '10', config]
port = free_port()
for bad in ('', rule + rule, rule.replace(' -g ', ' '),
            rule.replace(' -u ', ' '), rule.replace(' root ', ' m5 '),
            rule.replace('nowait.20', 'nowait.-1'), rule.replace('tcp', 'udp'),
            rule + '\0', rule + '#' * 2048):
    write(bad, port)
    assert subprocess.run(cmd, timeout=3).returncode == 1

write(rule, port)
p = subprocess.Popen(cmd)
try:
    with connect(p, port) as held:
        # Multiple simultaneous sessions. A reload must not disturb the
        # old handler or silently drop the keys-only flag on a bad line.
        with connect(p, port) as other:
            expect_session(other)
        write(rule.replace(' -i ', ' -s -i '), port)
        p.send_signal(signal.SIGHUP)
        time.sleep(.05)
        with connect(p, port) as other:
            expect_session(other, True)
        write(rule.replace(' -g ', ' '), port)
        p.send_signal(signal.SIGHUP)
        time.sleep(.05)
        with connect(p, port) as other:
            expect_session(other, True)
        expect_session(held)
    children = Path(f'/proc/{p.pid}/task/{p.pid}/children')
    if children.is_file():
        for _ in range(200):
            if not children.read_text().strip():
                break
            time.sleep(.01)
        else:
            raise AssertionError('unreaped handler')
finally:
    p.terminate()
    assert p.wait(timeout=3) == 0

# nowait.3 overrides -R 10. The third request closes the listener until
# the cooldown expires (a two-second window in the test build).
port = free_port()
write(rule.replace('nowait.20', 'nowait.3'), port)
p = subprocess.Popen(cmd)
try:
    for _ in range(2):
        with connect(p, port) as sock:
            expect_session(sock)
    with connect(p, port) as sock:
        assert not sock.recv(1)
    try:
        with socket.create_connection((host, port), timeout=1):
            raise AssertionError('rate limit missing')
    except ConnectionRefusedError:
        pass
    with connect(p, port) as sock:
        expect_session(sock)
finally:
    p.terminate()
    assert p.wait(timeout=3) == 0
print('PASS: SSH handler argv, streams, reload, reaping, rate limit and resume')
PY
