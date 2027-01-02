# Stamp P4 の配布候補を使った起動・メモリ・CPU 比較

対象は [旧ビルド 53193743222](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/actions/runs/53193743222) と [新ビルド 53261857370](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/actions/runs/53261857370)。
バージョン表記は同じでも内容が異なる。アイドル測定の INPUT は元の 16 MiB ファイルの SHA-256。
下記は ESP Emulator v1.7.0 での測定。実機確認は保留中。

## アイドル時の常駐プロセス

| 指標 | 53193743222 | 53261857370 |
| --- | ---: | ---: |
| 無線なしのプロセス数 | 7 | 5 |
| 無線なしのプール使用量（KiB） | 184 | 152 |
| 無線なしの CPU 時間（ms） | 4.3056 | 0.6669 |
| 無線なしのプロセス切り替え数 | 50 | 6 |
| SoftAP のプロセス数 | 11 | 9 |
| SoftAP のプール使用量（KiB） | 2,104 | 2,092 |
| うち名前を伏せたプロセス（KiB） | 1,848 | 1,868 |
| SoftAP の CPU 時間（ms） | 12.4485 | 5.6716 |
| うち bootsyncd の CPU 時間（ms） | 12.0911 | 5.3118 |
| SoftAP の常駐プロセス切り替え数 | 215 | 11 |
| SoftAP のシステム全体の切り替え数 | 765 | 179 |
| SoftAP のシステム busy tick / 全 tick | 0 / 10001 | 0 / 10001 |

各版で検査に合格した最初の 1 起動を採用し、約 50 秒間観測。操作なし、クライアントなし。
CPU は常駐プロセスの `/proc/PID/sched` の差の合計。前後のプロセス走査の一部を含む。
カーネルスレッド、測定シェル、C6 の CPU は含まない。切り替え数とシステムの
tick は別の指標で、CPU 使用率の改善幅をこの短い測定から推定できない。
プールは NOMMU の used から各時点の測定シェル分を引いた値。全プロセスの
vsize から測定シェルを引いた合計と照合し、PID とサイズが変わらないことも確認する。
各種の単体試験とは加算できない。

匿名タスクを除いた常駐プロセスの合計は 32 KiB 減少した。匿名タスクは 1,848 → 1,868 KiB と変動し、全体の減少幅は 12 KiB になった。

[旧版の無線なし](before/offline.txt)・[新版の無線なし](after/offline.txt)・
[旧版の SoftAP](before/ap.txt)・[新版の SoftAP](after/ap.txt)

## 動作と一時メモリ

新ビルドの結合イメージを入力に、通常起動、両コア、MicroPython、
コンソールの初回入力と再接続、SDIO 双方向転送、P4 と C6 の同時起動を確認。
コンソールは ttyGS1。hosted の判定は wlan0 生成まで。
さらに SoftAP 開始と DHCP 準備完了の表示を確認した。
CMD53 は 347 回、うち C6 の DMA 完了の補完は 196 回。
応答番号の不一致（25）が 1 回、タイムアウト表示は 0 回。
[ブリッジの補完範囲](../../../linux/tests/hosted-2027-01-02.md)を参照。
実際の電波、クライアント接続、無線上での DHCP リース、SSH ログインは未検証。

[新版のサービス試験](after/services.txt)ではログ 210 件の順序とローテーション、
SSH バナー、プロセス再起動、リスナーの停止と再開を確認。
[旧版](before/dhcp.txt)・[新版](after/dhcp.txt)ともループバックの DHCP 取得・更新・
解放・再取得とサーバー側の /24、/27 を確認。リース適用の追加ピークと CPU は
別々に 3 回ずつ採取した中央値。いずれも終了後のプール増分は 0。

| 指標 | 53193743222 | 53261857370 |
| --- | ---: | ---: |
| リース適用の追加ピーク（KiB） | 144 | 68 |
| リース適用の CPU（ms） | 1.744 | 1.270 |
| rootfs.squashfs（KiB） | 4,548 | 4,824 |
| カーネル Image（B） | 5,824,696 | 5,824,696 |
| .text + .rodata + .data + .bss（B） | 4,355,930 | 4,355,994 |

[旧](before/kernel.txt)・[新](after/kernel.txt)の kernel.config は SHA-256 一致。
各 debug アーカイブと rootfs に対し [profile-kernel.py](../../../linux/tools/profile-kernel.py)
を実行した。圧縮ファイルとセクションの大きさは実行中の RAM 使用量とは別に扱う。

## 再現方法と除外

無線なしでは [サービス試験の手順](../../../linux/tests/services-2027-01-02.md)
を使い、端末未操作で 65 秒待ってから測定する。旧版は監視方式が異なるため
アイドル測定終了で止めた。DHCP は各版で別のゲストを使い、offer、peer、
lease-probe を同時に組み込んだ。測定用 3 バイナリだけを RV32IMAC GCC 14.2.0、
uClibc-ng 1.0.57 とテスト用 bFLT 変換で作成しスタックは各 16 KiB。
配布物のサービスは置換せず、inittab を除く元の通常ファイルとモードを再圧縮後に照合した。

SoftAP は初期設定の信頼できる入力だけを使う。Node.js 24、Python 3、
SquashFS のツールと [P4 ランチャー](../../../tools/p4linux.py)のキャッシュが必要。
使い捨ての root 専用コピーで rootfs を再圧縮し、起動表示とプローブを有効にする。
展開時に権限を制限しており、非 root の動作や元のイメージの保護ビットは評価しない。
このコピーを実機に書き込まない。C6 は ESP-Hosted NG 1.0.6。起動時に
wlan0、DHCP 準備、SoftAP 開始を確認し、観測の両端で UDP 67 と udhcpd を検査する。
測定用シェルが初回走査中に拡張すると、取得時点によってプールと各プロセスの
合計が 8 KiB ずれることがあった。どちらも待機前に一度走査してから本測定を行う。
warmup 65 は下限。起動から約 180 秒で観測を始める。

ホスト側で旧版の試行が中断した 2 回、ホスト側で新版の試行が中断した 1 回、新版の初回 DHCP 準備を確認できなかった 2 回を集計から除外。
初回確認が遅れた [1 回目](after/pending-1.txt)と [2 回目](after/pending-2.txt)は
観測の両端で UDP 67 が開いていた。起動時の判定には不合格のため参考記録のみとした。
本表は安定した状態の比較用で、起動成功率を示さない。

このディレクトリから実行する。BEFORE と AFTER は展開済み結合イメージのパス。
CACHE はランチャーが使うキャッシュの絶対パス。

```sh
umask 077
python3 -B paired-idle.py stamp "$BEFORE" --cache "$CACHE" > /tmp/before-ap.txt
python3 -B paired-idle.py stamp "$AFTER" --cache "$CACHE" > /tmp/after-ap.txt
python3 -B idle-report.py /tmp/before-ap.txt /tmp/after-ap.txt
python3 -B idle-report.py before/offline.txt after/offline.txt before/ap.txt after/ap.txt
python3 -B ../../../linux/tools/profile-services/report.py before/dhcp.txt after/dhcp.txt after/services.txt
```
