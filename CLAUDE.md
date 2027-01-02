# M5Stamp P4 + Stamp-AddOn C6 の Linux 開発

## 実機に書き込む前の動作確認

リポジトリ直下で [tools/p4linux.py](tools/p4linux.py) を実行する。ホストは
x86_64 Linux、Python 3.9 以上、curl を使用する。P4 と C6 の同時実行には
Node.js 24 も使う。初回に公式配布物を取得して SHA-256 を照合する。
実機のフラッシュや eFuse への書き込みは行わない。

```sh
# 配布版の起動、最小構成での自動テスト、対話シェル
python3 tools/p4linux.py stamp --mode stock
python3 tools/p4linux.py stamp --mode check
python3 tools/p4linux.py stamp --mode shell

# C6 単体、P4 と C6 の SDIO 通信、wlan0 の生成まで要求する試験
python3 tools/p4linux.py --mode c6
python3 tools/p4linux.py stamp --mode sdio
python3 tools/p4linux.py stamp --mode hosted
```

**変更の検証には対象コミットから作った 16 MiB の結合済みイメージを指定する。**
`--image` を省略すると [v0.6.11](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/releases/tag/v0.6.11)
の配布版が使われる。配布版だけで確認した結果を、作業中のコードの合格として扱わない。

```sh
# P4_BIN は展開済みの全フラッシュイメージのパス
python3 tools/p4linux.py stamp --mode stock --image "$P4_BIN"
python3 tools/p4linux.py stamp --mode check --image "$P4_BIN"
python3 tools/p4linux.py stamp --mode console --image "$P4_BIN"
python3 tools/p4linux.py stamp --mode sdio --image "$P4_BIN"
```

| モード | 確認する内容 |
| --- | --- |
| `stock` | イメージをそのまま起動し、USB Serial/JTAG で Linux、機種名、OverlayFS、/boot、端末の待機表示または従来のシェルプロンプトを確認する。USB 経由の対話入力は未確認。 |
| `console` | 検証用の一時コピーで各端末の起動先を順に UART0 へ変更。通常の init で最初の1文字、ログイン環境、`exit` 後のコマンドを検証する。実機の入力デバイスは対象外。 |
| `check` / `shell` | 一時コピーの DTB で `init=/bin/sh` に切り替え、UART0 を使う。check は SMP、CPU online が `0-1`、/tmp の読み書き、MicroPython の `123 * 321 == 39483` を確認する。通常の init や起動サービスは通らない。 |
| `c6` | C6 の ESP-Hosted-NG が SDIO スレーブの初期化に到達することを確認する。 |
| `sdio` | Linux の SDIO カード認識、CMD52 の応答、非ゼロの CMD53 の読み書き、C6 が初期化要求を受けたこと、Linux の端末待機表示または従来のプロンプトを確認する。 |
| `hosted` | 上記に加え `M3-lab: wlan0 appeared` を要求する。インターフェース初期化が失敗したら非ゼロで終了する。 |

## エミュレーターの条件と限界

- [ESP Emulator v1.7.0](https://github.com/espressif/esp-emulator/releases/tag/v1.7.0)
  を使用する。P4 は旧 ROM `esp32p4_rev0_rom.elf`、仮想 eFuse rev 1.3、
  PSRAM 32 MiB。配布版のカーネルは Linux 7.2.11 NOMMU、2 コア SMP。
- C6 の既定値は [Espressif の NG 1.0.6](https://github.com/espressif/esp-hosted/releases/tag/release/ng-1.0.6)
  の `esp32c6/sdio_only`。このリポジトリ独自の C6 パッチは含まない。
  パッチの検証には [linux/m2/build-c6.sh](linux/m2/build-c6.sh) でビルドし、
  同一ビルドの結合済み C6 イメージと ELF を `--c6-image "$C6_BIN" --c6-elf "$C6_ELF"`
  で指定する。単体の `network_adapter.bin` は結合済みイメージの代わりには使えない。
- 同時実行では [tools/p4-sdio.mjs](tools/p4-sdio.mjs) が公式 WASM 版を2個起動する。
  Stamp-P4 は GPIO42 で C6 をリセットする。カード認識ログのため一時 DTB の loglevel を 4 から 7 に上げる。
  カードの CIS は仮想。CMD53 読取が ACK 付きで全ゼロの場合だけ、
  C6 がキューに入れた単一 DMA 記述子を検査し、実データと RX_EOF を反映する。
  [SLC の補完処理](tools/p4-slc.mjs) は ESP-EMU 1.7.0 の特定の WASM に依存する。
  更新時はバイナリのハッシュとレジスタ配置を再検証する。
- [2027-01-02 の統合ゲスト試験](linux/tests/hosted-2027-01-02.md)で、
  `hosted` は C6 の INIT 応答、Linux の wlan0 生成とコンソール待機まで合格した。
  CMD52 で PKT_LEN を分割読取中は C6 の実行単位を 64 命令に下げる。
  コマンドのタイムアウト、SoftAP と DHCP の起動状態は別に確認する。
  `ES_SDIO_LOAD_OK` だけでは C6 接続の証拠にならない。
  Wi-Fi、SoftAP、DHCP、SSH 疎通、USB ストレージは実機で別途検証する。
- 結果は `p4-results/` に保存される。テスト対象のコミット、イメージの SHA-256、
  モード、到達点を記録する。認証情報を含む生の初回起動ログは公開しない。
  エミュレーターの結果はリリース時の実機検証記録と区別する。

ランチャーの判定ロジックは `python3 linux/tests/test-p4linux.py` でオフライン検証できる。

## ユーザー空間の性能比較

[profile-runtime.sh](linux/tools/profile-runtime.sh) を変更前後の Linux に同じ条件で配置し、
`sh /tmp/profile-runtime.sh` を実行する。wlan0 の有無を揃え、経過時間、子プロセスを含む
CPU tick、NOMMU プールの追加使用量を比較する。Wi-Fi 設定の読み取りを変更したときは
コメントの多い出荷時設定も測る。[測定条件と比較結果](linux/tests/runtime-2027-01-02.md) を参照。

`m5-config` や設定の保存処理を変更したときは、機密情報を含まないテスト用設定で
`sh /tmp/profile-runtime.sh settings /tmp/fixture.txt` を実行する。
[初期設定と設定済みの比較](linux/tests/settings-2027-01-02.md)に従い、両条件の出力も照合する。

`bootsyncd` や自動実行設定を変更したときは `sh /tmp/profile-runtime.sh sync` で
差分検出、6ファイルの検査とコピー、自動再起動・自動実行設定の読み取りを測る。
[設定取り込みの比較](linux/tests/sync-2027-01-02.md)に従い、出荷時の設定でも確認する。
フラッシュへの書き込みと実機の USB 転送は別途検証する。

`m5-config get` の一括取得は `sh /tmp/profile-runtime.sh batch /previous` で測る。
`/previous` に変更前の実行ファイルを置く。パスを省略すると現行版の個別取得と一括取得を比較する。
[7項目の測定手順](linux/tests/batch-2027-01-02.md)に従い、出力の一致、中央値と p95、
子プロセスを含む CPU tick、処理中の追加メモリを確認する。

アイドル時の比較には [profile-idle.sh](linux/tools/profile-idle.sh) を検証用イメージだけに配置し、
通常の init で起動する。[アイドル測定手順](linux/tests/idle-2027-01-02.md)に従って
C6 の復旧中と待機中を分け、CPU tick と測定用シェルを除いた NOMMU プール使用量を比較する。
Wi-Fi の接続条件が異なる測定や `init=/bin/sh` の測定を混ぜない。

端末用の常駐メモリを比べる場合は、`M5 console ready` の表示後も入力を送らない。
Enter だけでもシェルが起動する。起動済みのシェルは `exit` で閉じるまで残る。
[未操作時の測定と再接続テスト](linux/tests/console-2027-01-02.md)を参照。

M3-lab の `bootsyncd` 変更時は [通知と待機の測定](linux/tests/bootsync-events-2027-01-02.md)
に従い、待機解除回数、スイッチ数、全常駐 CPU、プールと MemAvailable を区別する。
`BOOTSYNC_ZBB=1` は Zbb 対応を確認した環境だけで指定する。

M3-lab の `sysinfo` は post-build で `/usr/lib/board/sysinfo` を指す。
変更時は `sh linux/tests/test-sysinfo.sh` と[ゲスト試験](linux/tools/profile-sysinfo/README.md)を実行する。
[比較表](linux/tests/sysinfo-2027-01-02.md)と同様、計時と追加ピークの測定を分ける。
`SYSINFO_ZBB=1` は Zbb 対応確認済みの P4 に限る。実機の診断出力は公開しない。

M3-lab の `S05tmpfs` は post-build で `/usr/lib/board/s05tmpfs` を指す。旧シェルは比較用。
変更時は `sh linux/tests/test-native-s05.sh` と[起動比較](linux/tools/profile-s05/README.md)を実行する。
[結果](linux/tests/s05tmpfs-2027-01-02.md)と同じ初回・設定済みを区別し、保存の可否と
再起動後のアカウント・自動実行・設定を確認する。資格情報や UART ログは公開しない。
`S05_ZBS=1` は命令対応を確認した P4 向けに限る。

設定ツールの変更では `sh linux/tests/test-native-m5-config.sh` と[ゲスト比較](linux/tools/profile-config/README.md)を実行する。
[計測値](linux/tests/m5-config-2027-01-02.md)はプロセスプールの追加ピークと操作単位の CPU 時間で比較する。
一時 FAT の未確認保存、仮想フラッシュの再起動試験、実機の保存確認を区別する。USB 所有中は強制解除しない。

対話シェルを変更したら `sh linux/tests/test-m5sh.sh` と[ゲスト比較](linux/tools/profile-shell/README.md)を実行する。
既定は hush。`--mode console` だけでは m5sh が選択されないため、切替用の一時イメージも使う。
[実測値](linux/tests/m5sh-2027-01-02.md)の待機時・操作時・終了時を区別し、Zbs を旧 P4 向けに有効化しない。

常駐デーモンを比較するときは、[専用 C 版と DHCP の計測手順](linux/tests/services-2027-01-02.md) に従う。
M3-lab の `init`、`inetd`、`syslogd`、`udhcpc`、`udhcpd` は `lab-services` の個別 bFLT。
`/usr/lib/board/lease-apply` と5つのリンク先を確認し、変更前後を同じ条件で各3回起動する。
端末未操作で65秒待機後の50秒を取り、常駐量、CPU 時間、切り替え回数を分けて記録する。
`linux/tools/profile-services` は使い捨てゲスト専用。STA の更新・解放・再取得と SoftAP の
/24・/27 を別途検証し、通信試験と標準フックの測定を区別する。SDIO の通過だけで Wi-Fi 接続済みとしない。

SSH は [PID 1 監視の測定手順](linux/tools/profile-ssh/README.md)に従う。
`inetd` が PID 1 直下に1つあり、SSH 専用の `respawn` がないことを確認する。
異常終了、意図した停止、再接続、鍵限定ログインを端末の試験とは別に検査する。
自動実行用には [汎用 respawn の比較手順](linux/tests/respawn-2027-01-02.md)を使う。
`binfmt_flat: reloc outside program` がある起動は測定から外し、リンク方法を確認する。

`bootsyncd` の常駐部を変更したら [監視中の計測手順](linux/tests/bootsyncd-2027-01-02.md) に従い、
`sh linux/tests/test-bootsync-native.sh` と通常起動での比較を行う。
`/proc/PID/sched` で CPU 時間と切り替え回数を別々に確認し、USB の取り外し、
`boot-edit` の変更検知、C6 の復旧とリンク切断の検出周期を維持する。

`S40network` の変更時は [C 版の比較手順](linux/tests/network-native-2027-01-02.md) に従い、
`sh linux/tests/run-host-tests.sh` を実行する。M3-lab の `network-init` と M2/M3 の
`network-minimal` を確認し、オーバーレイに旧シェル版を戻さない。
測定は使い捨てゲストに限る。CPU とメモリを別々に測り、通常起動、設定変更、C6 復旧の
キュー・排他・完了通知を確認する。実機の無線接続とエミュレーターのタイムアウトを区別する。
