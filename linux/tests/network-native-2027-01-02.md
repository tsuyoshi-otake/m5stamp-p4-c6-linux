# M5Stamp P4 + C6 の S40network 全面 C 移行（2027-01-02）

ESP32-P4 エミュレーターで [前版](network-recovery-2027-01-02.md)（`29272816`）と比較した。
`wlan0` が現れない場合、起動処理に使った CPU 時間は **64.3%**、観測したメモリの最大増分は **82.3%** 減った。
起動と復旧の待ち時間は維持した。実機での無線接続、再接続速度、消費電力、C6 への書き込みは未検証。

## 前版 → C 版

| 処理 | CPU 時間（ms） | CPU 時間削減率 | プール最大増分（KiB） | 4秒後の増分（KiB） | 経過時間（秒） |
| --- | ---: | ---: | ---: | ---: | ---: |
| `start` | 161.524 → 57.708 | 64.3% | 1,920 → 340 | 896 → 160 | 30.474980 → 30.377466 |
| `apply c6link` | 134.485 → 20.491 | 84.8% | 1,060 → 172 | 24 → 24 | 37.306832 → 37.195978 |
| `apply hostname` | 71.874 → 1.724 | 97.6% | 2,004 → 172 | 4秒未満 | 0.071723 → 0.001807 |

- `start` は起動スクリプトからの呼び出し1回。OS 起動全体の所要時間は含まない。
- `apply c6link` は単独の復旧要求1回。MMC 再接続とリセットを試み、`wlan0 did not return` まで進んだ。終了コード0はキュー処理の完了を表す。復旧待ちの間は前版と同じ24 KiBで済む。
- `apply hostname` は同じ起動内で異なる名前に変更。CPU と経過時間は各3回の中央値、メモリは別の3回の最大値。CPU 時間の各値は前版が 75.458 / 71.800 / 71.874 ms、C 版が 6.314 / 1.688 / 1.724 ms。
- 全件で処理後に NOMMU プールの使用量が開始前に戻った。処理中の増分は常駐量に加算しない。

| 自動監視を有効にした通常起動後の約50秒（各1回） | 前版 | C 版 |
| --- | ---: | ---: |
| 起動後の観測区間（秒） | 98.69〜148.70 | 98.61〜148.62 |
| ユーザー空間の常駐合計（KiB） | 528 | 528 |
| `bootsyncd` の CPU 時間（ms） | 4.296615 | 4.301444 |
| `bootsyncd` の切り替え回数 | 50 | 50 |
| 2コア合計の使用 tick / 総 tick | 0 / 10001 | 0 / 10001 |
| 計測コードなしの SquashFS（KiB） | 4,768 | 4,804 |

[アイドル測定](idle-2027-01-02.md) と同じ `::once:/bin/sh /probe 65 50` を追加した。
端末入力なし。測定シェル分を除いたプール使用量を各プロセスの vsize 合計と照合した。
`/proc/PID/sched` で他の常駐プロセスの CPU 時間に増加はなかった。tick の分解能では小さな負荷の差を判別できない。

## 実装と BusyBox

- M3-lab の `/etc/init.d/S40network` は [C 版の制御処理](../buildroot-external/package/bootsyncd/src/net/main.c) への相対リンク。
  起動・停止、設定の読み込み、STA／SoftAP、設定の再適用、排他、完了通知まで C で行う。
- 単独の C6 復旧は同じ PID で [小型ワーカー](../buildroot-external/package/bootsyncd/src/c6-recover.c) に `exec` し、制御処理に戻る。
  [M2/M3 の初回起動用](../buildroot-external/package/network-minimal/src/minimal.c) も C に移した。シェル版へのフォールバックはない。
- BusyBox は維持した。`init`、`inetd`、`syslogd` の常駐合計は **428 KiB**。
  DHCP、NTP、モジュールのハッシュ表示、ログ取得、一部の起動・設定スクリプトにも依存が残る。S40network は必要な外部プログラムに引数を直接渡す。
  変更後の rootfs には BusyBox 系ファイル 11 本（展開時 1,926,764 バイト）、それらを指すシンボリックリンク 187 本、
  `#!/bin/sh` で始まる実行可能ファイル 26 本がある。展開時のファイルサイズをそのまま空き RAM の見込みには使えない。
  次に常駐量を減らすなら、PID 1 を変更する前に `inetd`（160 KiB）と `syslogd`（128 KiB）を個別に比較する。

## 再現条件

ESP Emulator v1.7.0、ESP32-P4、PSRAM 32 MiB、Linux 7.2.11 SMP。v0.6.11 のカーネルとブートローダーを使用。
前版の rootfs に `bootsyncd.mk` で作った `network-init`（101,540 バイト、スタック32 KiB）と
`c6-recover`（5,008 バイト、スタック16 KiB）を配置し、S40network をリンクに変更した。
RISC-V GCC 15.2.0、rv32imac、ilp32、uClibc-ng 1.0.57、静的 bFLT。Buildroot 全体の再ビルドは行っていない。

1. ネットワークを停止し C6 をリセットするため、**使い捨てゲスト限定**。
   [測定プログラム](../tools/profile-c6-recovery.c) を同じツールチェーンで `-Os`、静的 bFLT、スタック16 KiB で作り `/bench` に置く。
   `/etc/inittab` の `::respawn:/usr/sbin/bootsyncd` を `::once:/bin/sh /probe` に替える。
2. `rcS` で S40network に限り `"$i" start` を `/bench time start >/dev/ttyGS1 2>&1` に置換する。
   `/probe` は `exec >/dev/ttyGS1 2>&1`、`sleep 2`、`/bench time c6link` の順に実行。前後各3起動で CPU 時間と経過時間はそれぞれ一致した。
   `wait4` で対象と回収した子の user + system 時間を集計し、経過時間は単調時計で測った。
3. 2か所の `time` を `mem` に替え、前後各1起動の完走分を集計した。
   `/sys/kernel/board/nommu_pool` の `used` を繰り返し読み、処理直前の値を引いた。瞬間的な最大値は取り逃し得る。
   ポーリング中の CPU 値は比較に使わない。SDIO 5 MHz、4秒後のロック所有 PID、終了時のロック解放と要求ファイルの消滅、復旧時の `.netapply.done` の増加を確認した。
4. ホスト名の試験では `rcS` を元に戻し、別起動で `/probe` から `sleep 2` の後に次を実行した。完了カウンターは0から6まで増えた。

```sh
for n in 1 2 3; do
    for mode in time mem; do
        printf 'hostname=lab-%s-%s\r\n' "$n" "$mode" >/tmp/config.txt
        /bench "$mode" hostname
        read -r h </proc/sys/kernel/hostname
        test "$h" = "lab-$n-$mode" || exit 1
    done
done
```

ホストテスト 61 件が通過。STA／SoftAP、DHCP、国コード、送信出力、C6 復旧成功、並行変更などは模擬環境で確認した。
測定コードなしで通常起動、端末、SDIO を確認した。並列実行時に強制終了した試験は並列数を減らして再実行した。
別に M2/M3 用バイナリを検証用 rootfs に入れ、5 MHz でのロード成功、20 MHz 指定とロード済みモジュールの拒否（70）、初回待ちの打ち切りを確認した。

```sh
sh linux/tests/run-host-tests.sh
python3 tools/p4linux.py stamp --mode all --image "$P4_BIN"
python3 tools/p4linux.py stamp --mode console --image "$P4_BIN"
python3 tools/p4linux.py stamp --mode sdio --image "$P4_BIN"
```

| 計測コードなしの16 MiB イメージ | SHA-256 |
| --- | --- |
| 前版 | `45a2201056c847e2e66abe434d6121143b82837eb130d1c702c31ff997549fcd` |
| C 版 | `25c48ac2e226c6f4ae45eceb0091491619f2b22d95df450bfeb09c6469de09d7` |
