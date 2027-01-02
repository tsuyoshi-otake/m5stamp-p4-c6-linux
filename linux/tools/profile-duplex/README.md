# Stamp #102 — SoftAP で同時転送が止まるときの切り分け

[中断した試行](../../../docs/benchmarks/2026-12-15-issue-88/interrupted.csv)
と [Tab5 側](https://github.com/tsuyoshi-otake/m5stack-tab5-linux/blob/v0.8.8/docs/benchmarks/2026-12-15-issue-88/interrupted.csv)
の集計結果を表に示す。各方向の測定は同じ回番号でも時間幅が違う。

| 2026-12-15 実機 | 120 回の計測時間合計 | 末尾 3 回 | 末尾 RX / TX パケット | 末尾 dw-mci IRQ |
|---|---:|---:|---:|---:|
| Stamp AP | 34.08 秒 | 840 ms | 108 / 119 | 2,265 |
| Tab5 STA | 52.90 秒 | 780 ms | 0 / 1 | 22 |

両端とも 120 回の rx_drops 増分は 0。Tab5 の終盤には受信停止が見える。
Stamp の同時刻の状態はこのデータから判断できない。後続の成功記録とは分けて扱う。
障害の再現、原因の特定、修正後の実機検証は未完了。強制リセットや
自動再接続の追加は行っていない。以下は任意の試験ツールで、配布イメージには入らない。

## 同じ時間窓での再現試験

1. それぞれの M3-lab 用ビルド環境で CC を指定し、観測用コマンドを用意する。

   ```sh
   "$CC" -Os -D_GNU_SOURCE -std=gnu11 -Wall -Wextra -Werror -fPIC -static \
       -Wl,-elf2flt="-r -s 16384" -o observe linux/tools/profile-duplex/observe.c
   ```

2. 外部から接続できない試験用 WLAN に限定し、両端で observe と transfer.sh を
   /tmp に置く。Stamp が SoftAP、Tab5 が STA、SDIO 5 MHz とし、AP 起動直後、
   送信出力の再設定前後、連続再接続後を別の系列にする。系列ごとに少なくとも 3 回。
   各試行で機種、イメージの SHA-256、設定条件、試行番号を記録する。
3. 同一ホストから両シリアル端末にほぼ同時に次を送る。開始命令の送信時刻と
   最初の応答の受信時刻をホストの単調時計で控える。再接続まで観測を続ける。

   ```sh
   cd /tmp
   ./observe 240 > /tmp/window.csv &
   sh transfer.sh rx > /tmp/receive.txt &
   ```

4. 両受信側が待機してから、両端で `sh transfer.sh tx "$PEER" &` を実行する。
   PEER は対向の試験機（192.168.4.1～30）。5001/TCP に各 10 MiB のゼロ列を送る。
   受信の上限 155 秒、送信の上限 150 秒。送信終了だけでは成功としない。
   両方の receive.txt に rx done と期待した SHA-256 があることを確認する。
   初回は [前回と同じ負荷](../../../docs/benchmarks/2026-12-15-issue-88/README.md)
   を併用し、比較用に負荷なしでも繰り返す。
5. 中断した場合も再起動前に観測値を残す。リンク再接続、DHCP、双方向 ping、
   SSH の接続可否と再試行の成否を記録する。パスワード、機器固有のアドレスや
   C6 の生ログは保存しない。ホストで各端末のデータを
   `python3 -B linux/tools/profile-duplex/report.py window.csv` に渡す。
   開始時刻のずれを補正し、重なる範囲だけを比較する。発生点を特定できない
   時間差の試行は同時刻とみなさない。

## 観測範囲

- ms と end_ms はボードの単調時計で観測開始と終了。約 1 秒周期。
  link は 1 が up、2 が down。status は 1 が AP_ACTIVE、2 が CONNECTED。
  値が取れない項目は -1、巻き戻りや欠測を含む差分は NA。
- wlan0 の送受信数・バイト数・エラー・ドロップ、ARP 解決済みと解決待ちの件数、
  dw-mci 割り込み、es_duplex_reads、UDP 67/68 のソケット数を観測する。
  UDP 67 が開いていても DHCP の応答成功は保証できない。
  streams と tx_queue / rx_queue は 5001/TCP 確立中ソケットの本数とキュー合計 B。
  通常は無線レジスタを読まない。比較用に `./observe 240 --cmd52` を実行すると
  開始・終了時だけ status=ok を検査する。応答ありでもデータ経路の正常性は別に判定する。
- SDIO の送信待ちを詳しく見る回は、使い捨てのビルド用コピーだけで
  credit.patch を linux/buildroot-external/package/esp-hosted-ng/0053-credit.patch
  として追加し、既定の M3-lab イメージをビルドする。tx_waits はバッファ待ちの
  再試行数、token_errors はそのうち読取りエラー、tx_no_credit はリトライ枯渇数。
  待ち時間の実測値とは異なる。ログ出力や再試行条件は変えない。

## 自動検査

`python3 -B linux/tests/test-duplex.py` で合成した proc/sysfs 値、欠測と巻き戻り、
匿名化、模擬 nc による正常な転送、途中切断とエラーを確認。
`python3 -B linux/tools/profile-duplex/credit-test.py "$STAGED/sdio/esp_sdio.c"`
は既定のパッチ群適用済みで 0053 を含まないソースを一時コピーし、
対象関数だけを模擬 SDIO でホスト実行する。固定の esp-hosted 8626b42f に対して
50 回の待ちでの枯渇と一過性の読取りエラー 3 回からの成功を確認した。
観測器は GCC 14.2.0 と uClibc-ng 1.0.57 の RV32IMAC 試験用 bFLT で 22,648 B。
追加パッチ込みのモジュール全体と無線通信は未検証。
