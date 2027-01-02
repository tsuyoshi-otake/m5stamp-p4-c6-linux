# Stamp P4 のカーネル比較試験

通常の配布設定は維持する。ここでの変更は検証用。実機のWi-Fi、USB、割り込み復帰、電源再投入、障害記録の確認が済むまで、配布用の既定値には採用しない。

[ビルド結果、アイドル時のCPU・RAM、C6連携の判定](kernel-results.md)と[追加の最適化試験](kernel-followup.md)を参照。

## 試験の選択

リポジトリ直下から、通常のC68ビルドと同じESP-IDF、Buildroot、ベンダーソースを使う。OUTには空白とカンマを含まない絶対パスを指定する。試験ごとに別の出力先を作る。

```sh
bash linux/kernel-lab.sh baseline "$OUT"
bash linux/kernel-lab.sh log16 "$OUT"
bash linux/kernel-lab.sh idle "$OUT"
bash linux/kernel-lab.sh hrt "$OUT"
bash linux/kernel-lab.sh reservebits "$OUT"
bash linux/kernel-lab.sh exports "$OUT"
bash linux/tools/scheduler-matrix.sh "$OUT"
```

個別の差はbaselineと1項目ずつ比較する。組み合わせる場合はコンマ区切りで、例えば `both,log16,reservebits` を指定する。出力先は `$OUT/both_log16_reservebits` になる。exportsを追加する際は、先にexportsだけを除いた同じ構成を作る。各出力先のprofileに解決後の設定、vmlinux、Imageのバイト数とサイズ内訳を保存する。

| Issue | 選択肢 | 変更と確認点 |
| --- | --- | --- |
| [#124](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/124) | `log14 / log15 / log16 / log17` | printk 本文を16〜128 KiBに設定。起動と障害復旧で必要な記録の先頭・末尾が残るか確認する。 |
| [#125](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/125) | `fixed` | 0x48000000 に固定。Imageの7.5 MiB上限とCPU1引き継ぎ領域への重なりを検査。 |
| [#126](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/126) | `idle` | 250 Hzを維持したNO_HZ_IDLE。周期tick依存のCPU停止診断との併用を拒否。 |
| [#127](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/127) | `reserve` | NOMMUの予約量が確保できると判明した時点で探索終了。総量の判定は維持。 |
| [#128](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/128) | `exports` | 同じ構成の6モジュールの強い未定義参照を保持。再構築後に新規依存と未解決参照を検出。 |
| [#129](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/129) | `reservebits` | 予約が1ワードを超えるときに先頭・末尾の空きビットを数える。Zbb対応カーネルの __ffs / __fls を利用。 |
| [#130](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/130) | `hrt / pace` | 高精度タイマーとSDIO待ちの計測を分ける。paceのtx_backoffは初期値0。送信間隔の下限は1 ms。 |
| [#131](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/131) | `bfq / kyber / both` | 指定したスケジューラーを無効化。mq-deadlineは保持。複合試験では先頭に指定。 |
| [#132](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/132) | `novendor / novector` | 他社拡張とVを個別に解除。C、Zba、Zbbと代替命令経路を検査。 |
| [#133](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/133) | `direct / frag1` | SquashFSの直接展開とフラグメントキャッシュ1個を別々に選べる。LZ4とzlibは維持。 |
| [#134](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/134) | `tiny / standard` | SLUB_TINYと通常SLUB。標準設定は通常SLUB。 |
| [#135](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/135) | `q200 / q128 / q96` | SDIO送信の停止・再開しきい値を200/40、128/32、96/24で比較。送受信キューの深さとtruesizeを計測。 |
| [#136](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/136) | `quietbug / nomisc / notrace` | BUG詳細、DEBUG_MISC、FTRACEを個別に無効化。BUG、フレームポインター、ramoops、WDTは維持。 |

## 割り込み、CPU時間、メモリ

検証済みの16 MiB結合イメージを指定する。元ファイルには書き込まない。ESP Emulator、squashfs-tools、既存のp4linuxキャッシュを使用する。シェルの計測プロセスを含むので、前後で同じ方法、同じ時間帯、同じ無線状態に揃える。

```sh
python3 linux/tools/sample-kernel.py "$IMAGE" --cache "$CACHE" --warm 180 --duration 50
python3 linux/tools/sample-kernel.py "$IMAGE" --cache "$CACHE" --emulator-zbb --dtc "$DTC"
```

2番目の試験は一時イメージの両ハートのDTBにだけZbbを追加する。対象外のDTBを拒否し、起動後に両CPUのISA表示を照合する。標準DTBはrv32imafcのまま。C6のISA設定は変更しない。実機での命令使用はシリコンのリビジョン、両ハートの対応、実行経路を別途確認する。

- 実機では `sh profile-kernel-idle.sh 180 50` を使用する。無線なし、SoftAP、STAごとに3回以上繰り返す。wlanはインターフェースの存在だけを示すため、モードと通信条件を別途記録する。
- 2行のSYSTIMER割り込みをCPU別に集計し、CPU使用率は /proc/stat の非idle・非iowait時間を全時間で割る。IPI、softirq、ctxtの増分、MemAvailable、Slab、SUnreclaim、プールの最大連続空きと割り当て失敗も確認する。メモリはmeminfoがKiB、プールがバイト単位。
- SDIOのtx_usとretry_usは待機の累計マイクロ秒。32ビットの周回に注意する。queue_peak_bytesは優先度ごとの最大値で、合計して同時ピークとは扱えない。通信の前後で計測し、再接続とエラー後の回収も確認する。
- 同一ボード内で起動直後とキャッシュ温存時を分け、コマンド起動、対話遅延、SDの読み書き、SSH、双方向通信を比較する。割り込み低下だけでは消費電力の低下は判断できない。

## printk 静的領域

Linux 7.2.11のprintk.oをGCC 14.2.0で個別にコンパイルし、nm -Sで3シンボルを集計した。単位はKiB。起動後の空きRAM、保持できた行数、クラッシュ記録の長さはこの表には含まない。

| LOG_BUF_SHIFT | 本文 | 記述子 | メタデータ | 合計 |
| ---: | ---: | ---: | ---: | ---: |
| 17 | 128 | 48 | 352 | 528 |
| 16 | 64 | 24 | 176 | 264 |
| 15 | 32 | 12 | 88 | 132 |
| 14 | 16 | 6 | 44 | 66 |

[予約判定の比較と全試行データ](reserve-bench.md)には、アルゴリズム変更と専用命令の寄与を分けて記録した。
