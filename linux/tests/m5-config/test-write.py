#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the native transaction on a private tar-backed drive."""
import hashlib
import os
from pathlib import Path
import resource
import signal
import subprocess
import sys
import tempfile
import time

BINARY = str(Path(sys.argv[1]).resolve())
PACK = ('tar', '--sort=name', '--mtime=@0', '--owner=0', '--group=0',
        '--numeric-owner', '--mode=u=rwX,go=', '-cf')
MOUNT = """#!/bin/sh
set -eu
[ "$1" = -t ] && [ "$2" = vfat ] && [ "$3" = -o ] || exit 1
case "$4" in loop,rw,*) ;; *) exit 1 ;; esac
case "$FAULT" in
  denied) exit 127 ;;
  mount) exit 1 ;;
esac
tar -xf "$5" -C "$6"
echo "$5" > "$M5CFG_RUN_DIR/rw"
if [ "$FAULT" = edit ]; then mkdir "$6/.m5cfg.tmp"; fi
"""
UMOUNT = """#!/bin/sh
set -eu
read -r target < "$M5CFG_RUN_DIR/rw"
rm -f "$M5CFG_RUN_DIR/rw"
""" + ' '.join(PACK) + """ "$target" -C "$1" .
rm -rf "$1"/* "$1"/.[!.]*
case "$FAULT" in
  unmount) exit 1 ;;
  stale) echo 999 > "$M5CFG_RUN_DIR/.boot-generation";;
  race) echo concurrent >> "$M5CFG_BOOT_IMG";;
  host) echo "$M5CFG_BOOT_IMG" > "$LUN";;
  nosave) echo "late refusal" > "$M5CFG_RUN_DIR/.boot-nosave";;
esac
"""


def test(root):
    run = root / 'run'
    seed = root / 'seed'
    pub = root / 'pub'
    tools = root / 'bin'
    ctrl = root / 'udc' / 'usb0'
    lun = ctrl / 'device' / 'udc' / 'usb0' / 'gadget' / 'lun0' / 'file'
    for d in (run, seed, pub, tools, lun.parent, root / 'board' / 'lp_core'):
        d.mkdir(parents=True)
    lun.touch()
    for name, body in (('mount', MOUNT), ('umount', UMOUNT)):
        (tools / name).write_text(body)
        (tools / name).chmod(0o755)
    image = pub / 'boot.img'
    (seed / 'config.txt').write_bytes(b'\xef\xbb\xbf  hostname = old\r\nhostname=shadow\n# note\r\ndebug=1\n')
    (seed / 'credentials.txt').write_bytes(b'# example\n')
    subprocess.run([*PACK, image, '-C', seed, '.'], check=True)
    env = dict(os.environ, PATH=f'{tools}:/usr/bin:/bin', M5CFG_RUN_DIR=str(run),
               M5CFG_TMP=str(pub), M5CFG_BOOT_IMG=str(image), M5CFG_ASSUME_ROOT='1',
               M5CFG_HOME_M5=str(root), M5CFG_SYS_BOARD=str(root / 'board'),
               RUN_SYSTEM_CLASS_UDC_ROOT=str(ctrl.parent), M5CFG_SAVE_WAIT='0',
               M5CFG_APPLY_WAIT='0', LUN=str(lun), FAULT='')
    lock = run / '.boot-edit.lock'
    gen = run / '.boot-generation'
    marker = run / '.boot-nosave'
    ready = run / '.bootsync-ready'
    ack = run / '.boot-ack'

    def unpack(name):
        return subprocess.check_output(['tar', '-xOf', image, './' + name])

    def cleaned():
        for pat in ['.boot-edit.lock*', '.boot-reserve', '.m5cfg-*', '.boot-*.???*.*']:
            assert not list(run.glob(pat)), pat
        assert not list(pub.glob('.m5cfg-*'))

    def check(expected, key, value, data=None, verb='set', **opts):
        prev = image.read_bytes()
        p = subprocess.run([BINARY, verb, key, value], input=data or b'', env=dict(env, **opts),
                           capture_output=True, timeout=5)
        assert p.returncode == expected, (key, expected, p.returncode, p.stderr)
        if expected in (1, 2, 64) and opts.get('FAULT') != 'race':
            assert image.read_bytes() == prev
        return p.stdout + p.stderr

    def wait_for(proc, pred):
        end = time.monotonic() + 4
        while not pred():
            if proc.poll() is not None or time.monotonic() >= end:
                proc.kill()
                raise AssertionError(proc.communicate())
            time.sleep(0.01)

    def limit_space():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (4096, 4096))

    for key, value in [('hostname', '-invalid'), ('country', 'ABC'), ('wifi_ap_prefix', '28'),
                       ('wifi_ssid', 'a\nb'), ('wifi_psk', 'a\rb'), ('wifi_psk', '1234'),
                       ('lp_period', '999999999h'), ('lp_period', '1.2s'), ('password', ''),
                       ('ssh_password_auth', 'no'), ('channel', '01'), ('debug', '2'),
                       ('authorized_keys', 'ssh-ed25519 '), ('country', 'J1')]:
        check(1, key, value)
    check(64, 'missing', 'value')
    check(64, 'password', '-', b'no newline')
    check(64, 'password', '-', b'x\0truncated\n')
    marker.write_text('drive unavailable\n')
    assert b'not saved: drive unavailable' in check(2, 'hostname', 'test')
    marker.unlink()
    prev = image.read_bytes()
    p = subprocess.run([BINARY, 'set', 'hostname', 'new'], env=env, preexec_fn=limit_space,
                       capture_output=True, timeout=5)
    assert p.returncode == 1 and b'no room' in p.stderr
    assert image.read_bytes() == prev
    cleaned()
    check(1, 'hostname', 'new', FAULT='nosave')
    marker.unlink()
    for fault in ('mount', 'unmount', 'denied', 'edit', 'host', 'stale'):
        result = check(1, 'hostname', 'new', FAULT=fault)
        if fault == 'denied':
            assert b'busy (low memory)' in result
        lun.write_bytes(b'')
        cleaned()
    assert gen.read_text() == '999\n'
    prev = image.read_bytes()
    check(1, 'hostname', 'new', FAULT='race')
    assert image.read_bytes() == prev + b'concurrent\n'
    image.write_bytes(prev)
    gen.write_text('1')
    check(1, 'hostname', 'new')
    gen.unlink()
    lock.mkdir()
    token = f'{os.getpid()} 5\n'
    (lock / 'pid').write_text(token)
    check(1, 'hostname', 'new')
    assert (lock / 'pid').read_text() == token
    (lock / 'pid').write_text('2147483647 1\n')
    assert b'not confirmed' in check(3, 'hostname', 'new')
    cleaned()
    assert unpack('config.txt') == b'\xef\xbb\xbf  hostname=new\r\n# note\r\ndebug=1\n'
    assert gen.read_text() == '1\n'
    before = image.stat()
    assert b'no change' in check(0, 'hostname', 'new')
    assert before.st_ino == image.stat().st_ino and gen.read_text() == '1\n'
    # Failure before publication must leave previous metadata intact.
    request = run / '.boot-request'
    wanted = run / '.boot-wanted'
    old = wanted.read_bytes()
    request.unlink()
    request.mkdir()
    check(1, 'hostname', 'blocked')
    assert request.is_dir() and gen.read_text() == '1\n' and wanted.read_bytes() == old
    request.rmdir()
    request.write_text('1\n')
    cleaned()
    # Exercise real rename EXDEV and rollback if another filesystem is available.
    shm = Path('/dev/shm')
    if os.access(shm, os.W_OK) and shm.stat().st_dev != pub.stat().st_dev:
        with tempfile.TemporaryDirectory(dir=shm) as other:
            check(1, 'hostname', 'blocked', M5CFG_TMP=other)
            assert request.read_text() == gen.read_text() == '1\n'
            assert wanted.read_bytes() == old and not list(Path(other).iterdir())
            cleaned()
    check(3, 'debug', '')
    assert b'debug=' not in unpack('config.txt')
    synthetic = b'_test_' * 3
    result = check(3, 'password', '-', synthetic + b'\r\n')
    assert synthetic not in result and unpack('credentials.txt') == b'# example\npassword=' + synthetic + b'\n'
    check(3, 'lp_period', '010s', verb='menu-set')
    assert b'lp_period=010s\n' in unpack('config.txt')
    bonds = root / 'bonds'
    env['M5CFG_BLE_BONDS'] = str(bonds)
    check(64, image, 'ble-bonds.dat', verb='menu-put')
    bonds.symlink_to(image)
    check(1, bonds, 'ble-bonds.dat', verb='menu-put')
    bonds.unlink()
    bonds.write_bytes(b'\x00\x01trial')
    check(3, bonds, 'ble-bonds.dat', verb='menu-put')
    assert unpack('ble-bonds.dat') == bonds.read_bytes()
    check(64, bonds, '../x', verb='menu-put')
    lun.write_text(str(image) + '\n')
    check(1, 'hostname', 'newer')
    ready.touch()
    cmd = [BINARY, 'set', 'hostname', 'newer']
    proc = subprocess.Popen(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    reserve = run / '.boot-reserve'
    wait_for(proc, lambda: (reserve / 'pid').exists())
    proc.terminate()
    assert proc.wait(timeout=3) == 130
    cleaned()
    # Emulate a detached controller, explicit grant and generation-aware save.
    (ctrl / 'state').write_text('not attached\n')
    prev = image.read_bytes()
    opts = dict(env, M5CFG_SAVE_WAIT='3', M5CFG_APPLY_WAIT='3')
    proc = subprocess.Popen(cmd, env=opts, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    wait_for(proc, lambda: (reserve / 'pid').exists() and lun.read_bytes() == b'\n')
    (reserve / 'ready').touch()
    wait_for(proc, lambda: image.read_bytes() != prev)
    digest = hashlib.md5(image.read_bytes(), usedforsecurity=False).hexdigest()
    assert (run / '.boot-wanted').read_text().strip() == digest
    assert (run / '.boot-request').read_text() == gen.read_text()
    ack.write_text(f'0 {digest}\n')
    time.sleep(0.35)
    assert proc.poll() is None
    ack.write_text(f'{gen.read_text().strip()} {digest}\n')
    done = run / '.netapply.done'
    done.write_text('7')
    time.sleep(0.45)
    assert proc.poll() is None
    done.write_text('7\n')
    out, err = proc.communicate(timeout=3)
    assert proc.returncode == 0 and out == b'm5-config: saved to flash\n', (out, err)
    assert b'still being applied' not in err
    assert b'hostname=newer\r\n' in unpack('config.txt')
    cleaned()
    ready.unlink()
    prev = image.read_bytes()
    proc = subprocess.Popen([BINARY, 'set', 'country', 'JP'], env=opts,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    wait_for(proc, lambda: image.read_bytes() != prev)
    digest = wanted.read_text().strip()
    (run / '.boot-staged').write_text(f'12345 {digest}\n')
    (run / '.boot-flash-md5').write_text(digest + '\n')
    out, err = proc.communicate(timeout=3)
    assert proc.returncode == 3 and b'waiting for software reboot' in err, (out, err)
    cleaned()


with tempfile.TemporaryDirectory() as td:
    test(Path(td))
print('PASS: native config validation, FAT transactions, no-op, conflicts, cleanup, generation and apply')
