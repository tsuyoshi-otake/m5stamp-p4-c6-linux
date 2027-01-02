# m5-config ゲスト比較

通常の M3-lab は `lab-services` パッケージと Buildroot の elf2flt で作成する。
このディレクトリでは別途、既存の16 MiB M3-lab イメージに試験用の RV32 bFLT を組み込む。
旧版の `/usr/bin/m5-config` がシェルスクリプトであることが前提。
自分でビルドした信頼できる未設定イメージを使う。試験用のスクリプトを実機に入れない。

## 準備

Linux x86-64、Python 3.9 以上、pyelftools、curl、mtools、LZ4 対応 squashfs-tools、
riscv64-unknown-elf-gcc、binutils と RV32 用の uClibc が必要。
`UAPI` は `linux/` と `asm-generic/` の親、`UAPI_ARCH` は RISC-V の `asm/` の親。
`UC_HEADERS` はその libc をインストールしたターゲットの include、
`UC_LIB` は静的な libc.a と crt1.o のあるディレクトリ。
`UC_UAPI` に uClibc で使用した Linux ヘッダーの場所を指定する。
測定時は GCC 14.2.0、Linux UAPI 6.12.107、uClibc-ng 1.0.57
（RV32IMAC ILP32、NOMMU、time64、LFS、浮動小数点・スレッド無効）を使った。
比較用の pack.py と uc.ld はこの PIC 配置専用。別の ABI や一般の ELF には使わない。

```sh
set -eu
sh linux/tests/test-native-m5-config.sh
probe=linux/tools/profile-config
work=$(mktemp -d)
# P4_BIN に旧版の 16 MiB イメージ、上記の各環境変数にクロス環境の絶対パスを設定
sh "$probe/build.sh" "$work"
python3 "$probe/guest.py" bench "$P4_BIN" "$work" > "$work/samples.txt"
python3 "$probe/report.py" "$work/samples.txt"
python3 "$probe/guest.py" profile "$P4_BIN" "$work"
python3 "$probe/guest.py" live "$P4_BIN" "$work"
python3 "$probe/guest.py" persist "$P4_BIN" "$work"
```

初回は `tools/p4linux.py` のハッシュ検証付きダウンロードで ESP Emulator と ROM を取得する。
`--cache DIR` で既存のキャッシュを指定できる。出力は比較対象イメージの SHA-256 と計測行のみ。
元のイメージは読み取り専用で開く。実行時の一時ディレクトリは終了時に削除する。

| モード | 内容 |
| --- | --- |
| bench | 専用の一時 DTB、init=/bin/sh。サービスを起動せず、/tmp と /run は tmpfs。初期設定と2種類の加工データを新旧 CLI および Zbs 版に与え、出力を照合してから計時する |
| profile | 一時 FAT への入力、再マウント、無変更、保存禁止を確認後、profile-runtime.sh の settings と batch を実行。既存の tick 計測は簡易比較に用いる |
| live | 通常の init。ゲスト内の一時鍵と SSH ループバックで非対話コマンドとメニューを確認。USB ホスト所有時には拒否、ローカル所有時には保存と再読を確認 |
| persist | 一時コピーだけを --save-state で保存。USB ホストを持たない状態で hostname を変更し、通常の USB 設定に戻した2回目の起動で読み戻す |
| drive | Stamp P4 専用。USB ホスト所有中の更新を新旧の両方が拒否してロックを返すか確認 |

集計だけの再実行には `python3 linux/tools/profile-config/report.py linux/tests/m5-config/samples.txt` を使う。
計時とプール監視は別々の試行で行う。旧版、通常版、Zbs 版の識別子はそれぞれ 0、1、2。
メニューでの入力はファイルから与える。実際の端末は通常起動後に `m5-config menu` を開き、
1 → 0 → 2 → 0 → 0 と入力して Wi-Fi、System、メイン画面、シェルへの復帰を確認する。
実機検証では新規ホスト鍵、鍵データ、設定ファイルと機器固有の情報を含む UART ログを共有しない。
