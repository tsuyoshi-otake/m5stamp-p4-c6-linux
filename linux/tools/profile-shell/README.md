# m5sh ゲスト試験

このディレクトリは使い捨てのエミュレーター専用。通常ビルドには計測機能を入れない。
手元の信頼できる M3-lab の16 MiB 結合イメージを `P4_BIN` に指定し、リポジトリ直下で実行する。
試験用イメージは実機・公開用に使わない。`ssh` ではゲストの一時領域に試験用の鍵を生成する。

## ビルド

x86_64 Linux、Python 3.9 以上、pyelftools、curl、squashfs-tools（LZ4）、
riscv64-unknown-elf-gcc と binutils、Linux の RISC-V 用 UAPI ヘッダーを用意する。
`UAPI` は `linux/` と `asm-generic/` を含むディレクトリ。
`asm/` が別の場所ならその親を `UAPI_ARCH` に指定する。
以下は Debian のヘッダーを展開した例。ホストの x86 用 `asm/` は使わない。

```sh
sh linux/tests/test-m5sh.sh
probe=linux/tools/profile-shell
work=$(mktemp -d)
export UAPI=/path/to/headers/usr/include
export UAPI_ARCH="$UAPI/riscv64-linux-gnu"
sh "$probe/build.sh" "$work/bin"
```

`build.sh` は単体比較用。専用のリンカスクリプトと限定的な bFLT 変換を使う。
通常の M3-lab は Buildroot の respawn パッケージと elf2flt で作る。
両方で `respawn-start.S` と同じシェルソースを使用する。
`M5SH_BITS=0` はスカラー C、既定の `2` は RV32IMAC、`1` は明示的に選択する Zbs 対応機用。

## 実行

`board` は Stamp P4 で `stamp`、Tab5 で `tab5`。初回のみ公式エミュレーターと ROM を取得する。
`console` は新規の検証用イメージを作る。他のモードは一時ファイルを使い、SHA-256 と測定行だけを出力する。

```sh
set -e
board=stamp
run_guest() {
    python3 "$probe/guest.py" "$1" "$P4_BIN" "$work/bin" --cache "$work/cache"
}
python3 tools/p4linux.py "$board" --mode console --image "$P4_BIN" --cache "$work/cache"
python3 "$probe/guest.py" console "$P4_BIN" "$work/bin" --output "$work/opt.bin" --cache "$work/cache"
for mode in all console; do
    python3 tools/p4linux.py "$board" --mode "$mode" --image "$work/opt.bin" --cache "$work/cache"
done
for n in 1 2 3; do run_guest bench > "$work/bench-$n.txt"; done
python3 "$probe/report.py" "$work"/bench-*.txt
for mode in stress ssh lex zbench; do run_guest "$mode" > "$work/$mode.txt"; done
python3 "$probe/report.py" linux/tests/m5sh/timings.txt
```

- `bench` は通常の init の `once` で追加の PTY を作り、同じ起動中に hush、m5sh、m5sh-c を測る。
  `/proc/PID/stat` の実行名と応答を照合する。外部コマンドの実行中は `sleep 1` の開始150 ms後に観測する。
- `stress` は機能試験と起動終了100回。`ssh` は `m5@127.0.0.1` へ鍵認証で接続し、従来のシェルでリモートコマンドを実行する。
- `lex` は検証用 DTB で解析器だけを計測する。`MB_ZBS_STATUS=0` と各方式6行を確認する。
  `zbench` は Zbs のシェルを使う。仮想 CPU の対応は実機の命令対応を保証しない。
- 測定用 SquashFS は作成日時やファイルの更新時刻を含むため、再生成したイメージのハッシュは変わり得る。
  シェル単体のハッシュと[測定条件](../../tests/m5sh-2027-01-02.md)も照合する。
