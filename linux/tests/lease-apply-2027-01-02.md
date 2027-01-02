# Stamp P4 の DHCP リース適用（#120）

標準の IPv4 フックには軽量起動を採用した。start.S から envp を直接受け取り、
固定長の検査付き出力と部分書き込み対策、getdents64 によるフック確認で
動的確保を避ける。追加フック・IPv6・Avahi などは環境と引数を継承して
既存スクリプトに exec する。常駐 DHCP クライアントには処理を移していない。

## 使い捨てゲストでの結果

| bound | 経過中央値 µs | CPU 中央値 µs | 追加ピーク KiB | ピーク観測数 | 初回経過 / CPU µs |
|---|---:|---:|---:|---:|---:|
| 旧 | 1,366 | 1,289 | 68 | 5/5 | 881,666 / 880,852 |
| 新 | 1,042 | 959 | 28 | 5/5 | 2,513 / 2,062 |

[測定データ](lease-apply/loopback.txt)の LEASE 列は版、モード、経過 µs、CPU µs、
ピーク B、観測数、残量 B、wait status。旧→新の順に時間とメモリを個別に各 5 回。
初回を含む中央値を掲載した。最初の旧版のみ極端に長く、コールドスタートの差は
評価できない。全試行で終了後のプール増分は 0。

別途 lo の DHCP 応答器と既定の udhcpc で取得、更新、解放、再取得を確認した。
検証用 c-hook は本物の lease-apply を呼び DNS と状態を調べ、解放後は応答器の
通信用アドレスだけを戻す。観測した PID は同じで 32 KiB、5 秒間の待機時
CPU 増分は 0 ms。[Zbb 対応のクライアントでも再試験](lease-apply/zbb.txt)して
同じ手順が 28 KiB で完了。任意の比較でありフック単体の削減量には足していない。
クライアントの SHA-256 は `645229266001d2f7a240649ab8655138a947b70bbb4eb0c3db942996989ff41b`。
再試験は verify.py に `--client "$CLIENT"` を追加する。

## バイナリと互換性

同じ 16 KiB スタックで bFLT 27,740 → 11,508 B。ELF の text / data / bss は
21,248 / 6,336 / 8,592 → 9,280 / 2,160 / 16 B。リンクマップと nm -S で旧版の
__uClibc_main (330 B)、_stdio_fopen (464 B)、_vfprintf_internal (994 B)、
opendir (110 B)、readdir (70 B)、__malloc_from_heap (266 B) が新版で消えたことを確認。
この内訳は各関数本体のみ。最大のスタックフレームは status の 7,056 B、
そこから呼ぶ read_ssid は 1,072 B。試験用 GCC の -fstack-usage による静的な値。
同一の入力にフックだけを差し替え verify.py の条件で計測器なしで再圧縮した
SquashFS はパディング込みで 4,730,880 → 4,718,592 B。
新 bFLT の SHA-256 は `4b97bfc46ef7b0ecf3787a1a6d9e0d730c7e9c90268ec2119ad9cf6e6c3fdba3`。

ホストの `linux/tests/test-native-lease.sh` と `test-native-udhcpc.sh` が成功。
Option 121 優先、別 IF の DNS、書き込みエラー、長い値、標準外フックへの委譲、
失効時の動作などを確認。実機の C6 接続遅延、STA 再接続、経路と DNS は未確認。

入力は [SSH 試験](../tools/profile-ssh/README.md)と同じ系統の未設定 16 MiB 結合イメージ。
比較基点は `68764bdc422cfb3dc7e1c9b87bad39da7b13dc96`。入力の SHA-256 は
`573641c4e8d5c80f45f206307a01dd56bcef872bdb0216b23b5dabd2f27ce7e6`。
ESP Emulator 1.7.0 / ESP32-P4 rev1.3 / PSRAM 32 MiB、`init=/bin/sh` の使い捨て
ゲストで、通常の起動時間や Wi-Fi の実測値は含まない。RV32IMAC GCC 14.2.0、
静的 uClibc-ng 1.0.57、試験用 bFLT 変換を使用。配布版の値とは分けて扱う。
CPU は wait4 の子の user + system、経過時間は CLOCK_MONOTONIC、
追加ピークは nommu_pool の used の起動前との差の観測最大値。瞬間的な増加は見逃し得る。

## 再現手順

[試験環境](../tools/profile-config/README.md)と同様に UC_HEADERS、UC_LIB、
UC_UAPI を設定する。P4_BIN は未設定の試験用イメージに限る。作成する試験イメージを
実機に書き込まない。収録値の検算には最初の report.py だけを使える。

```sh
set -eu
src=linux/tools/profile-lease
python3 -B "$src/report.py" linux/tests/lease-apply/loopback.txt
out=$(mktemp -d)
sh "$src/build.sh" "$out"
python3 -B "$src/verify.py" stamp "$P4_BIN" "$out" > "$out/loopback.txt"
python3 -B "$src/report.py" "$out/loopback.txt"
```
