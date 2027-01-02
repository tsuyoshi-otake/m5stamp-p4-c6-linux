# SSH 監視を PID 1 に統合した場合の測定

[bootsyncd の手順](../profile-bootsync/README.md)と同じ入力・RV32 環境を使う。
`P4_BIN` は C 版 S05tmpfs とシェル版 sysinfo の入った未設定の16 MiB 試験イメージ。
`SYSINFO` は C 版の通常ビルドを指定する。実機や実際の利用者の設定、
秘密鍵を含むイメージは使用しない。作業は Linux x86-64 上のリポジトリ直下で行う。

## 収録データの検算

```sh
python3 -B linux/tools/profile-ssh/compare.py stamp linux/tests/inetd-init
```

各版3起動、各起動65秒待機後の50秒を比較する。共通の検算処理で測定シェルの
vsize を開始時と終了時にそれぞれ差し引き、残りのプール使用量が全常駐プロセスの
vsize 合計と一致することを確認する。測定用シェルのヒープだけが増えることがある。
それ以外の PID の入れ替わりや測定中のサイズ変更は許容しない。
新旧の比較では init と respawn を除くプロセスの名前、数、サイズが変わっていないことも検査する。

## 再測定

P4 と C6 を同時実行する sdio 試験には Node.js 24 も必要。

`UC_HEADERS`、`UC_UAPI`、`UC_LIB` を上記手順どおりに設定する。
`build.sh` は統合前の init ソースを履歴から取得し、統合後と同じ設定でビルドする。
旧版の S85ssh と watchdog-feed は入力イメージに含まれているものを使用する。
新旧の両方に同じ通知対応の bootsyncd と C 版 sysinfo を入れる。

```sh
set -eu
board=stamp
src=linux/tools/profile-ssh
monitor=linux/tools/profile-bootsync
out=$(mktemp -d)
sh "$monitor/build.sh" "$out/monitor"
sh "$src/build.sh" "$out"
daemon="$out/monitor/new"
for version in old new; do
    python3 -B "$src/image.py" "$version" "$board" "$P4_BIN" "$out" "$out/$version.bin"
    for run in 1 2 3; do
        python3 -B "$monitor/measure.py" "$board" "$out/$version.bin" "$daemon" --sysinfo "$SYSINFO"
    done > "$out/samples-$version.txt"
done
python3 -B "$src/compare.py" "$board" "$out"
python3 -B "$src/verify.py" "$board" "$P4_BIN" "$out" "$daemon" "$SYSINFO" --baseline
python3 -B "$src/verify.py" "$board" "$P4_BIN" "$out" "$daemon" "$SYSINFO"
python3 -B "$src/image.py" plain "$board" "$P4_BIN" "$out" "$out/plain.bin" \
    --bootsync "$daemon" --sysinfo "$SYSINFO"
for mode in all console sdio; do
    python3 -B tools/p4linux.py "$board" --image "$out/plain.bin" --mode "$mode"
done
```

`verify.py` は使い捨てゲストの inittab に試験ジョブを1つ追加する。
新旧とも親 PID、リスナー、SSH バナー、SIGHUP 後の PID、連続2回の異常終了、
子の回収と2秒の再試行を検査する。強制終了の直前から別 PID の TCP/22 待ち受けを
検出するまでをゲストの uptime で測る。ポーリング間隔は65 ms、時計の表示は10 ms 単位。
統合版は停止、再接続要求による意図しない再開の防止、鍵生成失敗、起動の競合、
鍵限定モードでのローカル接続2回も確認する。認証用の試験鍵はゲスト内で作成し、
シリアルログから試験マーカーだけを取り出す。`plain` には試験用のジョブを追加しない。

実機では USB シリアルから1個の inetd の親 PID と認証条件を確認し、外部から
SSH 接続・切断・再接続を行う。明示的な停止は別の管理経路を確保してから試す。
ローカル接続だけでは C6・無線区間や実機の watchdog 動作は検証できない。
