# M5Stamp P4 + C6 の SSH 監視統合（2027-01-02、#117）

SSH 専用の `respawn` を終了し、既存の PID 1 が直接 `inetd` を監視する。
**常駐プロセスが1個減少し、NOMMU プールの使用量は 180 → 164 KiB（16 KiB 減）**。
削減した20 KiB から init の増加分4 KiB を差し引いた。端末待機や
自動実行用の汎用 respawn による削減は含まない。

| 無線なしの通常起動 | 旧版 | PID 1 統合版 |
| --- | ---: | ---: |
| 測定シェルを除く常駐数 | 7 | 6 |
| init（KiB） | 24 | 28 |
| SSH 用 respawn（KiB） | 20 | 0 |
| inetd（KiB） | 28 | 28 |
| 全常駐プロセス（KiB） | 180 | 164 |
| 全常駐 CPU（ms / 50秒） | 0.678438 | 0.677563 |
| 全常駐のコンテキストスイッチ | 6 | 6 |
| システム全体のコンテキストスイッチ | 172 | 168 |
| 終了時の MemAvailable（KiB） | 7648 | 7616 |
| init の試験用 bFLT（バイト） | 6,576 | 8,432 |

各版を3回起動し、無入力で65秒待ってから50秒測定した。各列の指標は3回とも同値。
待機中の init、inetd、旧 respawn はいずれも CPU 増分・スイッチ数ともにゼロ。
全常駐 CPU の小差は bootsyncd で生じており、SSH の高速化とは解釈しない。
MemAvailable はシステム全体の推定値で、専用プールの空きとは別の指標。

## 監視と認証

- `S85ssh` はホスト鍵と設定を準備し、root 所有・0600 の通常ファイルを
  `/run/.es-inetd-request` へ rename する。PID 1 は `normal` または `keys` の
  固定値だけを受理し、実行ファイルと引数は固定する。rcS は受付確認を待たない。
  鍵生成時に残る補助ファイルも含めて専用のロックディレクトリを片付ける。
- 異常終了の再試行は単調時計で2秒、他の常駐ジョブの再試行は1秒。
  `stop` の後はネットワーク復旧時の `restart` や `reload` では再開しない。
  明示的な `start` で再開する。watchdog は意図した停止を除外し、
  PID 1 直下の生存中のリスナーを確認する。rcK 実行前に再起動要求を解除する。
- 既存の接続上限、`run-system -u`、パスワードと鍵限定モードの選択は維持。
  `autorun` の汎用 respawn は残す。イベント待機中に反復演算がないため
  この監視処理に新たな命令拡張は要求しない。

## 動作確認と速度

[旧版](inetd-init/baseline.txt)と[統合版](inetd-init/test.txt)の各ゲストで
リスナーを2回強制終了し、別 PID での TCP/22 待ち受けまでを測定した。
旧版は **2.11 秒、2.11 秒**、統合版は **2.10 秒、2.10 秒**。
検査間隔は65 ms、時刻表示は10 ms 単位。2秒の再起動待ちを維持した。
この差を高速化の根拠にはできない。

- 通常起動、最小構成の SMP・一時ファイル・MicroPython、SSH バナー、
  SIGHUP、連続異常終了、子の回収、停止中の再接続要求、同時起動、
  鍵生成失敗と復旧、鍵限定での m5 ユーザーのループバック認証・コマンド実行2回に成功。
- 別ゲストの[サービス試験](inetd-init/service.txt)でログ210件のローテーション、
  4回の SSH バナー、mdnsd の復帰、inetd の再起動と停止・再開を確認。
  `profile-services/services.sh` はこの試験で単独の once ジョブとして実行した。
  watchdog の誤検出と rcK への移行はホストの模擬試験で検査。
- `console` で ttyGS1 の初回入力、ログイン環境、終了・再入力を検査。
  `sdio` で ESP-Hosted-NG 1.0.6 の C6 と同時に実行し、カード認識、
  CMD52/53 の通信と初期化要求の到達を確認した。ネットワーク初期化には失敗し、
  wlan0、SoftAP、DHCP の動作は未確認。SSH の試験はローカル接続のみ。
- 実機の電源断、USB シリアル、C6 経由の SSH・再接続、ハードウェア watchdog は未確認。
  リリース判定には実機の結果が必要。

## 測定の再現

[手順](../tools/profile-ssh/README.md)と[測定データ](inetd-init/)を参照。
[通知対応版の試験](bootsync-events-2027-01-02.md)と同じ S05tmpfs 入力、C 版 sysinfo、
通知対応の bootsyncd、ESP Emulator 1.7.0、32 MiB PSRAM、Linux 7.2.11 NOMMU SMP。
比較用の新旧 init は GCC 14.2.0、uClibc-ng 1.0.57、RV32IMAC、-Os、
16 KiB スタックでビルドした。前回の入力に含まれた init は28 KiB、
同じソースを今回の比較用に再リンクした旧版は24 KiB。前回との単純な差は使わない。
試験ジョブを含まない結合イメージの SHA-256 は
`573641c4e8d5c80f45f206307a01dd56bcef872bdb0216b23b5dabd2f27ce7e6`。ゲストのユーザー空間を差し替えており、Buildroot 全体の再ビルドではない。

```sh
python3 -B linux/tools/profile-ssh/compare.py stamp linux/tests/inetd-init
sh linux/tests/run-host-tests.sh
```
