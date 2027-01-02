#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate numeric measurements and render the comparison tables."""
import argparse
import re
from collections import defaultdict
from pathlib import Path
from statistics import median

ROW = re.compile(
    r'(old|c|zbs) (first|normal) (\d+) ([a-f0-9]{64}) S5 run status=(\d+) '
    r'profile=([01]) wall=(\d+) cpu=(\d+) exec=(\d+) base=(\d+) peak=(\d+) '
    r'largest=(\d+) fail=0 phases=6 ((?:\d+ ){6})S5 end total=(\d+) '
    r'private=1 mounted=0 md5=1 nosave=0 pending=0'
)
MODES = {'old': 'シェル', 'c': 'C', 'zbs': 'C + Zbs'}
KINDS = {'first': '初回', 'normal': '設定済み'}


def read(path, board, rounds):
    groups = defaultdict(dict)
    images = {}
    for line_no, line in enumerate(path.read_text().splitlines(), 1):
        m = ROW.fullmatch(line)
        err = f'{path} line {line_no}'
        if not m:
            raise ValueError(f'{err} invalid measurement or failed boot')
        mode, kind, seq, sha, status, profile, wall, cpu, exe, base, peak, free, phases, total = m.groups()
        seq, status, profile, wall, cpu, exe, base, peak, free, total = map(
            int, (seq, status, profile, wall, cpu, exe, base, peak, free, total))
        key = (kind, mode)
        if seq in groups[key] or profile != int(seq == 0):
            raise ValueError(f'{err} duplicate or misclassified round')
        if sha != images.setdefault((key, profile), sha):
            raise ValueError(f'{err} different input in same test')
        if status and not (board == 'tab5' and mode == 'old' and status == 256):
            raise ValueError(f'{err} unexpected wait status')
        f, r, a, s, p, u = map(int, phases.split())
        if not 0 < f <= r <= a <= s <= p <= u <= wall < total or min(cpu, base, free) <= 0:
            raise ValueError(f'{err} invalid counters')
        if bool(exe) != bool(profile) or bool(peak) != bool(profile):
            raise ValueError(f'{err} missing or mixed profile')
        groups[key][seq] = dict(
            status=status >> 8, wall=wall/1000, cpu=cpu/1000, load=cpu*100/wall,
            total=total/1e6, execs=exe, peak=peak/1024, free=free/1024,
            ram=f/1000, fat=(r-f)/1000, prepare=(p-r-(s-a))/1000, stage=(s-a)/1000,
            save=(u-p)/1000, finish=(wall-u)/1000)
    for kind in KINDS:
        for mode in MODES:
            rows = groups[kind, mode]
            if set(rows) != set(range(rounds+1)):
                raise ValueError(f'{kind}/{mode} missing or extra rounds')
    return groups


def summarize(rows):
    timed = [v for k, v in rows.items() if k]
    d = {k: median(v[k] for v in timed) for k in timed[0]}
    d.update({k: rows[0][k] for k in ('execs', 'peak', 'free')})
    d['low'] = min(v['wall'] for v in timed)
    d['high'] = max(v['wall'] for v in timed)
    d['exits'] = ','.join(map(str, sorted({v['status'] for v in rows.values()})))
    return d


def tables(groups):
    stats = {k: summarize(v) for k, v in groups.items()}
    layouts = [
        ('S05 中央値 ms | 範囲 ms | CPU ms | 1コア換算 | 起動全体 s | 終了値',
         '{wall:.3f} | {low:.3f}–{high:.3f} | {cpu:.3f} | {load:.1f}% | {total:.3f} | {exits}'),
        ('exec 回 | 追加ピーク KiB | 最大連続空きの最小値 KiB',
         '{execs} | {peak:.0f} | {free:.0f}'),
        ('RAM・初期化 | FAT 選択 | 設定・認証・自動実行 | ファイル展開 | 取外し・保存 | 終了処理',
         '{ram:.3f} | {fat:.3f} | {prepare:.3f} | {stage:.3f} | {save:.3f} | {finish:.3f}'),
    ]
    for title, fmt in layouts:
        yield '| 状態 | 実装 | ' + title + ' |'
        yield '| --- | --- |' + ' ---: |' * (title.count('|')+1)
        for kind, label in KINDS.items():
            for mode, name in MODES.items():
                yield f'| {label} | {name} | ' + fmt.format(**stats[kind, mode]) + ' |'
        yield ''


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('board', choices=['stamp', 'tab5'])
    parser.add_argument('file', type=Path)
    parser.add_argument('--rounds', type=int, default=5)
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error('require a positive number of rounds')
    print('\n'.join(tables(read(args.file, args.board, args.rounds))))
