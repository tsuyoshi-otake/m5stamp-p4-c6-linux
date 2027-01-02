# bootsyncd の無操作時測定

ESP Emulator 1.7.0 で通常の `/sbin/init` と各サービスを起動する。
試験用の未設定の M3-lab 結合イメージ（16 MiB）を使い、入力イメージは変更しない。
実機のダンプや個人の設定は使わない。出力は数値、固定のプロセス名・状態、SHA-256 に絞る。
初回起動時に生成される鍵やパスワードを含むシリアルログは保存しない。

## 収録した測定値を検算する

リポジトリのルートで Python 3.9 以上を使う。

```sh
python3 -B linux/tools/profile-bootsync/report.py stamp linux/tests/bootsync-events
```

`samples-old.txt` と `samples-new.txt` は各3回、末尾が `-count.txt` のファイルは
起床回数用の各1回。専用命令版の `samples-zbb.txt` は動作確認用の1回で、比較の中央値には含めない。
各回の先頭にイメージとデーモンの SHA-256 を順に記録する。
プロセス別の結果は同じ PID の `IDLE before sched` と `IDLE after sched` の差を取る。
`report.py` は版内の SHA-256 や常駐量が異なる標本、観測中に子が生成された標本、
PID・メモリ量の変化、プール外割り当て、計測漏れなどがあれば集計を中止する。

## 再測定

Linux x86-64、Python 3.9 以上、pyelftools、curl、LZ4 対応の squashfs-tools、
Git、RV32IMAC 用の GCC、binutils と静的 uClibc が必要。
[設定ツールの試験環境](../profile-config/README.md)と同様に
`UC_HEADERS`、`UC_LIB`、`UC_UAPI` を設定する。クロスコンパイラの既定の接頭辞は
`riscv64-unknown-elf-`。旧版はこのリポジトリの `0c3f7d26008ac05298810bd190a61d9215bf9805`。
比較には同一のコンパイラ、ライブラリ、試験用のリンカスクリプトと bFLT 変換を使う。

`P4_BIN` に [S05tmpfs のゲスト試験](../profile-s05/README.md)で使った
C 版 S05tmpfs とシェル版 sysinfo を含むイメージを指定する。
`SYSINFO` は [sysinfo の比較手順](../profile-sysinfo/README.md)で作った通常の C 版。
この2つで [sysinfo 比較時の通常版](../../tests/sysinfo-2027-01-02.md)と同じ構成になる。
既に C 版 sysinfo が入ったイメージを使う場合は `--sysinfo "$SYSINFO"` を省く。
計測中の入力や C6 の接続は行わない。

```sh
set -eu
src=linux/tools/profile-bootsync
board=stamp
out=$(mktemp -d)
sh "$src/build.sh" "$out"
for version in old new; do
    for run in 1 2 3; do
        python3 -B "$src/measure.py" "$board" "$P4_BIN" "$out/$version" --sysinfo "$SYSINFO"
    done > "$out/samples-$version.txt"
    python3 -B "$src/measure.py" "$board" "$P4_BIN" "$out/$version-count" --count \
        --sysinfo "$SYSINFO" > "$out/samples-$version-count.txt"
done
python3 -B "$src/measure.py" "$board" "$P4_BIN" "$out/zbb" --sysinfo "$SYSINFO" > "$out/samples-zbb.txt"
python3 -B "$src/report.py" "$board" "$out"
python3 -B "$src/verify.py" "$board" "$P4_BIN" "$out"
```

最後の `verify.py` は応答時間と保存手順の試験。別の使い捨てイメージで
`init=/bin/sh` と `ROOT=/tmp/board` の試験用デーモンを使い、ネットワーク設定要求、
書き込み終了、取り外しを模擬する。結果は通常起動の無操作時測定と分けて扱う。

## 数値の意味

- 試験用のルートファイルシステムに [profile-idle.sh](../profile-idle.sh) を置き、
  `::once:/bin/sh /probe 65 50` を追加する。起動サービス開始後に65秒待ち、シェル組み込みの
  FIFO タイムアウトで約50秒観測する。測定区間に出力やプロセス列挙を行わない。
- `ms` は bootsyncd のみ、`total_ms` は測定シェルを除く全ユーザープロセスの
  `se.sum_exec_runtime` 増分（ms）。`switches` と `total_switches` は同じ対象の
  `nr_switches` 増分、`system_switches` はカーネルスレッドも含むシステム全体の増分。
  コンテキストスイッチと監視ループの起床は別々に測る。
- `pool` は NOMMU プールの使用バイト数から測定用シェルの vsize を引いた値。
  他のユーザープロセスの vsize 合計と照合する。`daemon` は bootsyncd 単体の vsize（バイト）。
  カーネル側の空きメモリ `MemAvailable` は別に記録する。
- `monitor waits` は別起動の計数用デーモンが `/run/.bootsync-probe/wakes` に書いた累積値の差。
  確認用にプローブへ追加した処理は、観測直前と直後の2回だけこれを読む。
  計数用デーモンの CPU 時間・使用メモリは最適化の比較から除く。
  FIFO を読み書き両用で開いた測定シェルが待機終了時にこれを閉じると、監視対象の
  `/run` に `IN_CLOSE_WRITE` が届くことがある。この影響を推定で差し引かず、
  試験中に観測した起床をすべて計上する。
- `SOURCES` はデーモンが出力したファイル通知、リンク通知、USB 通知のフラグをこの順で示す。
  0 は無効、1 は有効。USB の2はローカル編集専用。計測対象のカーネルに含まれる機能で
  条件が変わるため、未対応のカーネルでの結果から実機の通知対応時の値は推定しない。
