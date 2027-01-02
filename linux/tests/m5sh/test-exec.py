#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise m5sh with redirected input. Only generated data leaves the shell."""
import os
from pathlib import Path
import select
import signal
import subprocess
import sys
import tempfile

SHELL, FAULT = (Path(p).resolve() for p in sys.argv[1:])


def start(exe, cwd, **extra):
    env = {k: os.environ[k] for k in ('ASAN_OPTIONS', 'UBSAN_OPTIONS') if k in os.environ}
    env.update(PATH='/bin:/usr/bin', HOME=str(cwd), PWD=str(cwd), LC_ALL='C')
    env.update(extra)
    return subprocess.Popen([exe], cwd=cwd, start_new_session=True, env=env,
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)


def stop_group(proc):
    try:
        os.killpg(proc.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    proc.wait(timeout=5)


def run(cwd, script, code=0, exe=SHELL, **env):
    with start(exe, cwd, **env) as proc:
        try:
            out, err = proc.communicate(script.encode(), timeout=6)
        except subprocess.TimeoutExpired:
            stop_group(proc)
            raise
        assert proc.returncode == code, (script[:200], proc.returncode, err)
        assert b'Sanitizer' not in err and b'runtime error:' not in err, err
        return out, err


def commands(root):
    sub = root / 'sub'
    sub.mkdir()
    (sub / '.hidden').touch()
    (sub / 'z').write_bytes(b'a\0b\nc\n')
    (sub / 'a').touch()
    script = """cd sub
pwd
ls
cat z
export M5='hello world'
echo "$M5" '' end
cd
pwd
"""
    # No external applets available. Confirm that frequent forms really are builtins.
    out, err = run(root, script, PATH='/no-m5-programs')
    assert out == (f'{sub}\na\nz\na\0b\nc\nhello world  end\n{root}\n').encode() and not err, (out, err)
    (root / 'rows').write_text('first\nsecond\n')
    # Differential test for supported common syntax plus one whole-line fallback.
    script = r"""export V='a b'
printf '<%s>\n' '' "$V" '\' '日本語' space\ here
echo "$V" > 'file name'
echo next >> 'file name'
cat < 'file name' | tr a-z A-Z | cat
while read -r x; do echo "[$x]"; done <rows
echo once >> count && echo twice >> count
false | true
echo $?
true | false
echo $?
exit 23
echo unreachable
"""
    for exe in ('/bin/sh', SHELL):
        result = run(root, script, 23, exe=exe)
        assert (root / 'file name').read_bytes() == b'a b\nnext\n'
        assert (root / 'count').read_bytes() == b'once\ntwice\n'
        (root / 'count').unlink()
        (root / 'file name').unlink()
        if exe == SHELL:
            assert result == expected, result
        else:
            expected = result
    assert b'[first]\n[second]\n' in expected[0]
    # No shebang. ENOEXEC must pass the path and arguments exactly once.
    tool = root / 'local-script'
    tool.write_text('echo "$V:$1"\n')
    tool.chmod(0o755)
    out, err = run(root, "export V=abc\nlocal-script 'two words'\n", PATH=':/bin')
    assert out == b'abc:two words\n' and not err
    tool.chmod(0o644)
    run(root, './local-script\n', 126)
    run(root, 'm5sh-no-such-program\n', 127)
    run(root, 'cat <missing\n', 1)
    run(root, 'echo nope >sub\n', 1)
    run(root, 'exit 25\n', 25)
    out, err = run(root, 'yes input | head -n 1\necho done\n')
    assert out == b'input\ndone\n' and not err
    # A payload larger than a pipe must flow before the shell starts waiting.
    data = bytes(range(256)) * 1024
    (root / 'bulk').write_bytes(data)
    run(root, 'cat bulk | cat | cat | cat | cat | cat > result\n')
    assert (root / 'result').read_bytes() == data


def reject_before_execution(root):
    saved = root / 'unchanged'
    saved.write_bytes(b'sentinel')
    for line in ('echo >unchanged |', "echo >unchanged 'open", 'echo >unchanged >other',
                 'echo >unchanged $BIG', 'echo >unchanged ' + 'x ' * 32,
                 'echo >unchanged' + '|cat' * 6, 'echo >unchanged\0tail',
                 'echo >unchanged'.ljust(513)):
        out, err = run(root, line + '\n', 2, BIG='x' * 1600)
        assert not out and err and saved.read_bytes() == b'sentinel', (line, err)
    assert not (root / 'other').exists()


def failures(root):
    for kind in ('exec', 'fork', 'pipe'):
        # The first stage blocks unless it is killed and reaped on setup failure.
        if kind == 'exec':
            line, status = '/bin/true', 126
        else:
            line, status = '/bin/sleep 20 | cat | cat', 1
        out, err = run(root, line + '\necho $?\necho ready | cat\n',
                       exe=FAULT, M5SH_TEST_FAIL=kind)
        assert err and out == f'{status}\nready\n'.encode(), (kind, out, err)


def repeat(root):
    with start(SHELL, root) as proc:
        try:
            base = Path(f'/proc/{proc.pid}')
            children = base / 'task' / str(proc.pid) / 'children'
            for i in range(100):
                command = f'export A={i} B=test\necho "$A:$B" > in\ncat < in | cat > out\necho ok\n'
                proc.stdin.write(command.encode())
                proc.stdin.flush()
                assert select.select([proc.stdout], [], [], 5)[0], i
                assert proc.stdout.readline() == b'ok\n'
                assert (root / 'out').read_text() == f'{i}:test\n'
                if (base / 'fd').is_dir():
                    assert {p.name for p in (base / 'fd').iterdir()} == {'0', '1', '2'}
                if children.is_file():
                    assert not children.read_text().strip(), i
            _, err = proc.communicate(b'exit 0\n', timeout=5)
            assert not proc.returncode and not err, err
        finally:
            if proc.poll() is None:
                stop_group(proc)


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    commands(work)
    reject_before_execution(work)
    failures(work)
    repeat(work)
print('PASS: shell commands, redirects, pipes, fallback, failures, 100 FD/child checks')
