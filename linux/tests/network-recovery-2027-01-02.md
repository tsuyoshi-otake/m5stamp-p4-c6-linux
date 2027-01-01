# M5Stamp P4 + C6 の S40network のメモリと CPU 時間（2027-01-02）

C6 が応答しないとき、復旧待ちで増える NOMMU プール使用量が **948 KiB から 24 KiB** に減った。
1回の処理で使う CPU 時間は 24.6% 減った。既存の再試行間隔とハードウェアの待ち時間は維持した。

| 指標 | 変更前 | 変更後 |
| --- | ---: | ---: |
| `apply c6link` 開始4秒後のプール増分（KiB） | 948 | 24 |
| 同処理中に観測した最大のプール増分（KiB） | 2,184 | 1,060 |
| 1回の CPU 時間（ms） | 177.983 | 134.211 |
| タイムアウトまでの経過時間（秒） | 37.339022 | 37.307637 |
| 通常の `start` 開始4秒後のシェルの vsize（KiB） | 948 | 896 |
| 計測コードを含まない SquashFS（KiB） | 4,768 | 4,768 |

`wlan0` が現れず復旧を断念する経路を測った。復旧待ちの間だけ空くメモリは 924 KiB。
復旧処理が終わると旧版も変更版も測定開始前の使用量に戻った。
実機の Wi-Fi 再接続時間や転送速度は未測定。

## 変更内容

- [S40network](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/blob/292728168621810f7f702d3201ef3e89a4a5d8b4/linux/m3-lab/rootfs-overlay/etc/init.d/S40network) は通常の起動時に
  ライブ設定の処理を定義する前に終了できる。起動中に変更要求が届いた場合はロックを保持し、キューを処理する。
- `apply c6link` が単独なら、シェルでリンク状態を調べてサービスを止め、
  [復旧用プログラム](../buildroot-external/package/bootsyncd/src/c6-recover.c) に `exec` する。
  PID、要求ファイル、ロックを引き継ぐ。複数キーの変更やプログラムが未導入の場合は既存のシェル処理を使う。
- [SDIO の再初期化](../buildroot-external/package/bootsyncd/src/c6-rebind.c) では6秒待ってからホストを切り離す。
  リンク断が続いていれば2秒後に再接続し、10秒間確認する。必要な場合のみ GPIO42 で1秒間リセットし、
  3秒待って再接続してから15秒間確認する。C6 更新用の予約とロック所有者をチェックする。
- 結果を同じ PID のシェルに返し、復旧した場合だけ Wi-Fi を再設定する。後続要求も処理してから完了を通知する。
  メモリ不足などでシェルに戻れない場合は最大2回再試行する。失敗時は自分のロックだけを解除して要求を残す。

## 再現方法

ESP Emulator v1.7.0、ESP32-P4、PSRAM 32 MiB、Linux 7.2.11 SMP。
v0.6.11 のカーネルとブートローダー、[前回](bootsyncd-2027-01-02.md)の rootfs（`a74e900f`）を使用した。
変更版には `S40network` と `/usr/lib/board/c6-recover` だけを差し替え・追加した。
RISC-V GCC 15.2.0、rv32imac、ilp32、uClibc-ng 1.0.57 を使用し、`bootsyncd.mk` のビルド手順で
5,624バイトの bFLT を作成した。スタックは16 KiB。Buildroot 全体の再ビルドは行っていない。

1. **使い捨ての検証用イメージ限定**。この試験はネットワークを停止し、C6 のリセットを試みる。
   [測定プログラム](../tools/profile-c6-recovery.c) をターゲット用の `-Os`、静的リンク、bFLT、
   スタック16 KiB でビルドし、`/bench` に配置する。自動復旧との重複を防ぐため `/etc/inittab` の
   `::respawn:/usr/sbin/bootsyncd` を `::once:/bin/sh /probe` に置き換える。`/probe` は次の内容とする。

   ```sh
   #!/bin/sh
   exec >/dev/ttyGS1 2>&1
   sleep 2
   /bench time c6link
   /bench mem c6link
   echo NPROBE_FINISHED
   ```

2. 前後各3回起動し、毎回同じ順番で2要求を実行した。表の復旧に関する4指標は各3回とも一致した。
   `time` は `wait4` で処理本体と回収した子の user + system 時間を取得し、経過時間は単調時計で測る。
   `mem` は `/sys/kernel/board/nommu_pool` の `used` を繰り返し読み、要求直前の値を引く。
   瞬間的なピークは取り逃し得る。監視側のポーリングが負荷を生むため、CPU 時間には `time` の結果だけを使う。
   4秒後にロックの PID が測定対象と一致し、各要求の終了時にロックが消え、`.netapply.done` が1ずつ進むことを確認した。
   `rc=0` は要求の処理完了を示す。各回ともログには `wlan0 did not return` が出た。
3. 通常起動は別に前後各1回測った。`rcS` で `S40network start` のみをバックグラウンド起動し、
   4秒後に `/proc/$!/stat` の第23フィールドを読み、`wait` してから次に進む。これはシェル単体の値。
4. 自動監視を有効にした変更版を別途起動し、[アイドル計測](idle-2027-01-02.md)の
   `::once:/bin/sh /probe 65 50` で自動復旧後の約50秒を確認した。測定シェルを除いた常駐合計は
   前回と同じ 528 KiB。`bootsyncd` は 4.296615 ms、切り替え50回。他の常駐プロセスの CPU 時間は増えなかった。
5. ホストでは復旧成功、無応答、並行する設定変更、更新中の排他、シェル復帰失敗を模擬する。
   測定コードを含まないイメージでは通常起動、端末、SDIO を個別に検査する。

```sh
sh linux/tests/test-bootsync-native.sh
python3 linux/tests/test-network-recovery.py
python3 tools/p4linux.py stamp --mode all --image "$P4_BIN"
python3 tools/p4linux.py stamp --mode console --image "$P4_BIN"
python3 tools/p4linux.py stamp --mode sdio --image "$P4_BIN"
```

| 16 MiB イメージ | SHA-256 |
| --- | --- |
| 変更前・復旧測定 | `6b3045832eb9219e01223b592b1a44d592658b8c6ef4b8ece0c34110eeb2b4d4` |
| 変更後・復旧測定 | `8316f77ca2afef1e4cd01d0052ead515502823dfd4076a69fd9dd5f23adc7b23` |
| 変更後・計測コードなし | `45a2201056c847e2e66abe434d6121143b82837eb130d1c702c31ff997549fcd` |
