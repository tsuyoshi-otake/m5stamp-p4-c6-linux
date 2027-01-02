#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run the host-built interactive shell on a real Linux PTY. No board needed."""
import fcntl
import os
from pathlib import Path
import pty
import select
import subprocess
import sys
import tempfile
import termios
import time

PROMPT = b'M5-EDIT> '


def controlling_tty():
    os.setsid()
    fcntl.ioctl(0, termios.TIOCSCTTY, 0)


def exercise(exe, root):
    (root / 'bin').mkdir()
    test = root / 'bin/xyztest'
    test.write_text('#!/bin/sh\necho path-completion\n')
    test.chmod(0o755)
    (root / 'bin/xyzskip').touch(mode=0o644)
    (root / 'prefixOne').touch()
    (root / 'prefixTwo').touch()
    (root / '色猫').touch()
    (root / '色狐').touch()
    (root / 'bad;command').touch()
    env = {k: os.environ[k] for k in ('ASAN_OPTIONS', 'UBSAN_OPTIONS') if k in os.environ}
    env.update(PATH=str(root / 'bin'), HOME=str(root), PS1=PROMPT.decode())
    master, slave = pty.openpty()
    attrs = termios.tcgetattr(slave)
    proc = subprocess.Popen([exe], stdin=slave, stdout=slave, stderr=slave,
                            env=env, cwd=root, preexec_fn=controlling_tty)

    def receive(first=False):
        # A redraw starts with CR + prompt. Only a fresh line ends in LF + prompt.
        marker = PROMPT if first else b'\n' + PROMPT
        deadline = time.monotonic() + 5
        data = bytearray()
        while not data.endswith(marker):
            if not select.select([master], [], [], max(0, deadline - time.monotonic()))[0]:
                raise AssertionError(('timed out', proc.poll(), bytes(data[-200:])))
            data.extend(os.read(master, 1))
        return bytes(data).replace(b'\r\n', b'\n')

    def check(keys, *expected):
        os.write(master, keys)
        for value in expected:
            data = receive()
            if value is not None:
                assert b'\n' + value + b'\n' in data, (keys, value, data)

    try:
        receive(first=True)
        check(b'echo first\recho second\r', b'first', b'second')
        check(b'\033[A\033[A\r', b'first')
        check(b'echo draft\033[A\033[B\r', b'draft')
        check(b'echo a\recho b\recho c\recho d\recho e\r', b'a', b'b', b'c', b'd', b'e')
        check(b'\033[A' * 5 + b'\r', b'b')
        check(b'echo ac\033[Db\r', b'abc')
        check(b'xecho abc\033[H\033[3~\033[Fd\r', b'abcd')
        check('echo 猫犬'.encode() + b'\033[D\177' + '鳥'.encode() + b'\r', '鳥犬'.encode())
        check(b'ec\tOK\r', b'OK')
        check(b'xyz\t\r', b'path-completion')
        check(b'echo pre\t\r', b'prefix')
        check('echo 色\t\r'.encode(), '色'.encode())
        check(b'echo ./prefixO\t\r', b'./prefixOne')
        check(b'echo bi\t\r', b'bin/')
        check(b'echo bad\t\r', b'bad')
        check(b'echo no >cancelled\003', None)
        check(b'echo $?\r', b'130')
        check(b'echo ' + b'a' * 507 + b'\r', b'a' * 507)
        overflow = b'echo no >truncated'
        check(overflow.ljust(513) + b'\177\recho OK\r', None, b'OK')
        check(b'echo no >invalid\0\r', None)
        assert not any((root / f).exists() for f in ('cancelled', 'truncated', 'invalid'))
        check(b'echo finished\r', b'finished')
        os.write(master, b'\004')
        assert proc.wait(timeout=5) == 0
        assert termios.tcgetattr(slave) == attrs
    finally:
        if proc.poll() is None:
            proc.kill()
        proc.wait()
        os.close(master)
        os.close(slave)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as temp:
        exercise(Path(sys.argv[1]).resolve(), Path(temp))
    print('PASS: editor PTY, completion, UTF-8, paste, limits and tty restore')
