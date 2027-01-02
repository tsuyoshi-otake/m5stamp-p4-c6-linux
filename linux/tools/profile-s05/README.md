# S05tmpfs のゲスト試験

測定に使うのは、未設定の M3-lab 結合イメージ（16 MiB、従来のシェル版 S05、
前段の C 版 m5-config 入り）。実機のダンプ、鍵、普段使う Wi-Fi 設定は持ち込まない。
エミュレーターは各回独立した一時ディレクトリで実行し、入力イメージを変更しない。
テスト中のフラッシュと UART には生成した秘密値が含まれる。公開するのは数値だけにする。

## 手順

Linux x86-64、Python 3.9 以上、pyelftools、curl、mtools、LZ4 対応 squashfs-tools、
RV32IMAC に対応する GCC と binutils、NOMMU 用 uClibc のヘッダーと静的ライブラリが必要。
[前回のビルド環境](../profile-config/README.md)と同じく、`UC_HEADERS` にターゲットの include、
`UC_LIB` に libc.a と crt1.o のディレクトリ、`UC_UAPI` に Linux ヘッダーの
ルートを指定する。クロスコンパイラの接頭辞は既定で `riscv64-unknown-elf-`。
`P4_BIN` には自分で用意した信頼できる上記の結合イメージを指定する。

```sh
set -eu
sh linux/tests/test-native-s05.sh
src=linux/tools/profile-s05
out=$(mktemp -d)
sh "$src/build.sh" "$out"
python3 "$src/verify.py" stamp "$P4_BIN" "$out"
python3 "$src/measure.py" "$P4_BIN" "$out" --jobs 2 --rounds 5 > "$out/results.txt"
python3 "$src/report.py" stamp "$out/results.txt"
python3 "$src/report.py" stamp linux/tests/s05/samples.txt
```

- `build.sh` は通常版、時刻通知を入れた C 版と Zbs 版、測定器と命令テストを作る。
  `../profile-config/uc.ld` と `pack.py` はこの実験用 PIC 配置に限る。製品イメージは
  Buildroot の elf2flt と post-build の 32 KiB スタック設定を使う。
- `verify.py` は通知なしの通常版をシンボリックリンクで組み込み、
  `tools/p4linux.py stamp --mode all` を実行する。次に使い捨ての初回ゲストで
  2アカウントの SHA-512 形式の適用、設定の権限、マウント解除、保存マーカーを確認し、
  `m5-config` でホスト名を保存する。UID だけを書き出す `main.sh` を Tab5 では
  `boot-edit` で保存する。Stamp では未設定の仮想 FAT に起動前に mcopy で配置し、
  起動後は `boot-edit` の拒否を確認する。
  その仮想フラッシュを使って再起動し、ホスト名、アカウント状態、自動実行の UID と
  0xf40000 以降のバイト一致を確認する。Stamp の変更時だけ USB ホストを外す。
- `measure.py` は RV32 で 256 マスク × 32 ビット位置の `bext`・`bset` と
  C 演算を照合する。次に初回イメージと設定済みイメージを全版で共有して起動する。
  既定では最初の版を一度起動して保存領域を作る。掲載値は前回の使い捨てゲストで
  ホスト名 `cfg-roundtrip` を保存した結合イメージを `--configured` で指定した。
  このオプションで読み込むのは 0xf40000 以降だけ。実機用のファイルは渡さない。
- `--variants old c zbs` が既定。並列数や版を分ける場合は、同じ初回用・設定済み用の
  2入力を使い、出力を連結して集計する。別ゲストの起動を並行できるが、各ゲスト内で測るのは
  S05 の1回のみ。試験ツールは製品 rootfs には含めない。

## 数値の読み方

`probe.c` は rcS で S05 を呼ぶ箇所から起動する。各条件の0番だけを別の計測に使い、
その回の経過時間・CPU 時間を中央値から除外する。1〜5番はゲストの
`CLOCK_MONOTONIC` と `wait4` のユーザー＋システム CPU 時間を記録する。
CPU 時間には待ち合わせ済みの子孫を含む。終了後も生きるデーモンの将来の負荷は含めない。
1コア換算は各回の CPU 時間を経過時間で割った値の中央値。CPU 時間の総量とは別の指標になる。

内部境界は fd 8 の通知を観測した時刻。数値は開始からの µs で、
RAM 完了 f、ドライブ選択 r、コピー前 a、コピー後 s、自動実行準備後 p、
取り外し・保存後 u の順。シェル版はコピー前、C 版はコピー後にパスワードを適用するので、
認証・設定・自動実行は `(p-r)-(s-a)`、ファイル展開だけは `s-a` で比べる。
時刻には通知・スケジューリングによる遅れも含まれる。起動全体は Linux の単調時計の起点から
rcS 末尾の観測点までで、電源投入からの ROM、ブートローダー、実機の通信確立は含まない。

0番の回は測定対象の子ツリーに限定して成功した exec を数え、S05 自身の起動も1回とする。
`/sys/kernel/board/nommu_pool` を繰り返し読み、起動前からの `used` の追加ピークと
観測中の `largest_free` の最小値を記録する。短時間のピークを取りこぼす可能性がある。
1〜5番にある exec と peak の 0 は未計測を表す。ここでのメモリは常駐 RSS、ページキャッシュ、
RAM ディスクを含む全システム消費量とは異なる。

`report.py` は重複や欠落、入力の不一致、割当失敗、権限・保存・マウントの異常を拒否する。
Tab5 の旧シェルのみ、6区間を通過した後の終了値 1（wait status 256）を残して併記する。
中央値の差は同じシミュレーターとこの入力に限った結果。仮想 CPU の命令対応を実シリコンの判定に使わない。
