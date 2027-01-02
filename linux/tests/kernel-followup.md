# Stamp P4 + C6 追加の最適化試験

[既存の比較](kernel-results.md)に続く試験。通常ビルドではSoftAPのDHCP準備通知を有効にした。カーネルの追加設定は試験専用。実機の検証記録には流用しない。

## 再現と切り戻し

[環境の準備](kernel-lab.md)後、リポジトリ直下で実行する。保持シンボルは同じ構成で作り直す。深度32は両コマンドを実行する前にVの末尾へ `,depth32` を追加する。個別試験は該当する選択肢だけを追加・削除し、出力先を分ける。

```sh
V=both,log16,fixed,idle,hrt,reservebits,novendor,novector,direct,frag1,nomisc,quietbug,notrace,pace,q128,tiny,dce,loop2,smallfirst,irqcost,zba,rxguard,rxpair
bash linux/kernel-lab.sh "$V" "$OUT"
bash linux/kernel-lab.sh "$V,exports" "$OUT"
python3 linux/tools/sample-kernel.py "$IMAGE" --cache "$CACHE" --warm 15 --duration 10 --dtc "$DTC" --emulator-zba
python3 tools/p4linux.py stamp --image "$IMAGE" --cache "$CACHE" --mode hosted --require-dhcp --timer-control lowres --dtc "$DTC"
```

IMAGEは16 MiBの結合済み試験イメージ、DTCはdtcへのパス。通常の配布ビルドにはP4_KERNEL_LABを設定しない。比較用カーネルはLinux 7.2.11、GCC 14.2.0、SMP、HZ=250、PSRAM 32 MiB。既存の試験用rootfsのカーネルモジュールを入れ替えた。今回のユーザー空間全体を含むBuildroot再ビルドやリリースバイナリの試験は未実施。

## カーネルとメモリ

- #139 の `dce` を加えた時点でImageは 4,176,868 Bから 3,839,588 Bへ縮小。計測などを含む統合版は 3,847,780 B（以前の公開シンボル削減版比 −329,088 B）。Image差分と実行時の空きRAMは別指標。
- #138 の `loop2` で初期2台を確認。上限は固定しない。追加の `depth32` はキュー深度だけを変更する。両方のloopでnr_requestsを確認した。
- #141 の `smallfirst` で4 MiB側を先に探索する。深度128の終了時に6 MiB側は未使用。長時間の断片化や大きなexecの成功率は別途比較する。
- #142 の `irqcost` は計測専用。`/proc/p4_service` の各行はCPU、IRQ番号（64はその他、65以降はsoftirq）、回数、合計ns、起動後最大ns、16階級。入れ子の処理時間を差し引き、差分ヒストグラムでp99の範囲を出す。割り込み入口やスケジューラなど計測外の時間がある。
- #129 は `reservebits,zba`。Zbbのctz/clzとZbaのsh2addを局所使用。一時DTBだけで拡張を宣言し、両ハートで認識を確認した。既定ISAのままでも起動する。実機の命令対応と性能向上は未確定。

無線なし、起動後の計測スクリプトで15秒待機、10秒観測、各1回。busyは2コアの/proc/stat差分。計測コード自身の負荷を含む。採否には各3起動以上、loop追加・解除、同期I/Oと起動時間のp95、割当失敗数の比較が必要。

| 深度 | MemAvailable (KiB) | Slab (KiB) | 最大連続空き (B) | SYSTIMER/秒 | busy tick |
|---:|---:|---:|---:|---:|---:|
| 128 | 10,816 | 3,800 | 6,291,456 | 10.79 | 9/2020 (0.45%) |
| 32 | 10,912 | 3,800 | 6,291,456 | 12.09 | 10/2021 (0.49%) |

## P4とC6の連携

- #137 は `rxguard`。20ビットの差分に上限を設け、大きい受信長は再読してから確保する。不安定な場合はホストを解放して最大2回再試行する。厳格判定はAP準備後のコマンド失敗も不合格にする。正常な最大集約長は実機で再確認する。
- #135 の `rxpair` は検査済みの2フレームに限定し、先頭が半分以上なら元のskbを使う。2番目はコピーし、それ以外は従来の分割を使う。実機でrx_reused、rx_saved_bytes、保持量、破棄と遅延を比較する。
- #140 ではリース復元後に通知し、PIDとUDP待受を再確認。通知不能なら従来の最大1秒待ちに戻る。比較時はnetwork-initに `-DDHCP_FIXED_WAIT` を付ける。ホスト試験とRV32オブジェクトのコンパイルを実施。以下のゲストでは以前のユーザー空間を使い、カーネル側だけを比較した。
- ESP Emulator 1.7.0、C6 NG 1.0.6、深度128、タイマー引数だけ一時変更。無線側は補完ブリッジを使用した。合格範囲はwlan0、SoftAP起動とDHCPサーバー準備まで。端末によるリース取得は未検証。

- 低分解能ticklessの結果は 3/3（PASS、PASS、PASS）。実機採用には長時間の通信、再接続、USB、時刻と休止復帰の確認が必要。

## 試験入力のSHA-256

一時DTB・採取スクリプト反映前の結合イメージ。正式ビルドのハッシュは別途取得する。

| 入力 | SHA-256 |
|---|---|
| DCE試験 | `82a03215e527de2f030812366f0a91e659b27e11a37a1d319d0970f091b5f995` |
| 統合版 深度128 | `5b0ddfc5452bc8d3a5ef7c64b7f3539a9a9c3bd3e45097891c7a0176a91e8764` |
| 統合版 深度32 | `79dbe05952032be45ba0f2d62102fb91da1d76452fdc679dbc28784fa2ee3eba` |
| C6 | `1bdd44ac2c822384818b3387691262dbcbde1f2a7a4c1cd2231bece2c12a73f6` |
