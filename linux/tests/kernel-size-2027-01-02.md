# 最終カーネルの構成と削減候補（#121）

v0.6.12 の検証用ビルド 53193743222 の debug アーカイブと同じ配布候補の
rootfs を解析した。[数値と設定のハッシュ](footprint-kernel.txt)を収録した。

| 対象 | バイト |
| --- | ---: |
| .text | 3,236,754 |
| .rodata | 436,680 |
| .data | 495,520 |
| .bss | 186,976 |
| rootfs 内のモジュールファイル計 | 344,780 |
| BFQ に帰属するシンボル | 23,780 |
| Kyber に帰属するシンボル | 3,872 |

`nm -S` の名前で分類し同じアドレス範囲を二重に集計しない。各機能の
シンボルは上記セクションと重なる。共有関数、アラインメント、無名の定数、
初期化領域の解放や動的確保があるため、削除後の RAM 削減値には換算できない。

## 設定と実験

`release-build.sh` → `build-c68.sh` → `build-m1.sh` の順に呼び出す。
基底の linux.config にネットワーク・M3-lab・C68 の構成が重なる。
実験用の断片はそれらの後に作り、Linux の依存解決後に確認する。
最終設定は NOMMU、SMP、inotify、LZ4・zlib 対応。I/O スケジューラーの
自動選択や SD カード利用への影響を試せるよう、既定の mq-deadline を残す。

```sh
python3 linux/tools/profile-kernel.py "$DEBUG_DIR" "$EXTRACTED_ROOT"
for choice in none bfq kyber both; do
    P4_KERNEL_TRIM="$choice" bash linux/release-build.sh --vendor "$OUT/$choice" --profile m3-lab
done
```

`DEBUG_DIR` には対応する kernel.config と vmlinux を置く。
`CROSS_COMPILE` で GNU size、nm の接頭辞を指定できる。
`P4_KERNEL_TRIM` は外す機能を指定する。通常は未指定（none）。
SMP、USB、SDIO、C6、LP、表示、障害記録、watchdog、メモリ予約、bFLT、
利用者のファイル形式と復旧経路は維持する。起動時の未使用だけでは削除しない。

設定の重複、別機能への波及、mq-deadline の消失はホスト試験で検査した。
候補ごとのフルビルド後、同じボードで各3回、起動時間と
`/sys/block/*/queue/scheduler`、MemTotal、MemAvailable、Slab、
SUnreclaim、NOMMU プール、負荷後の回収、着脱、Wi-Fi 復旧を照合する。
この測定が揃うまでは既定値を変更しない。復元時は変数を解除して再ビルドする。
