# sysinfo の比較手順

対象は未設定の M3-lab 結合イメージ（16 MiB、C 版 S05tmpfs と旧シェル版 sysinfo を収録）。
`P4_BIN` には信頼できるビルド成果物を指定する。各試験は一時ディレクトリに別の
SquashFS を作り、エミュレーターで起動する。実機ダンプや個人の設定を入れず、起動時に生成される
鍵・パスワード・UART 全文・一時イメージは保存も公開もしない。

## 測定の再現

Linux x86-64、Python 3.9 以上、pyelftools、curl、LZ4 対応 squashfs-tools、
RV32IMAC 対応の GCC と binutils を用意する。クロスコンパイラの既定接頭辞は
`riscv64-unknown-elf-`。変更する場合は `CROSS_COMPILE` を設定する。

- [シェルの試験環境](../profile-shell/README.md)に従い、`UAPI` に Linux の
  `linux/` と `asm-generic/` を含むディレクトリ、`UAPI_ARCH` に RISC-V の
  `asm/` を含むディレクトリを設定する。
- 計測器だけが uClibc を使う。[設定ツールの試験環境](../profile-config/README.md)と同様、
  `UC_HEADERS` をターゲットの include、`UC_LIB` を libc.a と crt1.o のディレクトリ、
  `UC_UAPI` を対応する Linux ヘッダーのルートに設定する。

リポジトリのルートで以下を実行する。最後の行は保存済み結果の再集計だけにも使える。

```sh
set -eu
src=linux/tools/profile-sysinfo
out=$(mktemp -d)
board=stamp
sh linux/tests/test-sysinfo.sh
sh "$src/build.sh" "$out"
python3 -B "$src/guest.py" plain "$board" "$P4_BIN" "$out"
python3 -B "$src/console.py" "$board" "$P4_BIN" "$out"
python3 -B "$src/guest.py" bench "$board" "$P4_BIN" "$out" > "$out/samples.txt"
python3 -B "$src/report.py" "$out/samples.txt"
python3 -B "$src/report.py" linux/tests/sysinfo/samples.txt
```

## 試験ごとの条件

- `build.sh` は通常版、Zbb 版、改行検出の境界試験、計測器を作る。逆アセンブルで
  `orc.b` と `ctz` の有無も検査する。試験用リンカスクリプトと pack.py はこの環境専用。
  製品ビルドでは Buildroot の elf2flt と post-build の 16 KiB スタック設定を使う。
- `plain` は旧シェルをリンクに置き換えた通常版だけを追加する。`tools/p4linux.py --mode all`
  で通常起動と UART の基本動作を確認する。
- `console.py` は使い捨てイメージで init を起動し、転送した端末から検査を実行する。
  rcS 後の旧版・新版と `usb-lun state` を照合する。診断時に USB の所有権を操作しない。
  端末を UART0 に転送し、通常表示と長い status の表示を比較する。
  試験用の一時ファイルはゲスト内で bind mount し、試験後に解除する。
- `bench` は `init=/bin/sh`、無線なしの隔離環境。カーネルのログ閲覧を制限し、
  root と UID/GID 1000 で時刻・負荷・メモリなどの変動値を除いた出力を比較する。
  ログが途中で増えた場合に限り最大4回までやり直す。測定前に照合を終える。
- `bench.c` はウォームアップ後に標準出力と標準エラーを /dev/null へ向けて
  10回×3セットの経過時間と CPU 時間を測る。ピークは別の10回で測る。
  さらに別の1回で自分が起動した子孫だけの exec 成功数を調べる。
  追加ピークは `nommu_pool` の used の最大観測値と計測直前との差。
  終了後の used・alloc_fail・親の FD 数の増分が0で、子が残っていないことを検査する。
- 既存方式も `sh /tmp/profile-runtime.sh sysinfo /previous /zbb` で測る。
  CPU は呼び出し元シェルと回収済みの子の tick。追加メモリは別の8回をシェルから観測する。
  実機で Zbb の可否が不明なら第3引数を省く。実機用の旧シェルは overlay から別名で配置する。
  `report.py` は3実装を含むゲストの完全な記録専用。
- CPU 時間は処理量、経過時間は応答待ち、CPU 使用率は1コア換算の占有度を示す。
  短いピークをサンプリングで取り逃すことがある。プール使用量とシステム全体の
  MemAvailable は別の値。常駐サービスのアイドル消費とは分けて扱う。
