# ローカルコンソール待機の比較

[計測記録](../../tests/console-init-2027-01-02.md)の検算はリポジトリのルートで行う。

```sh
python3 -B linux/tools/profile-console/compare.py stamp linux/tests/console-init
```

## 再実行

Linux x86-64 上で[SSH 監視の測定手順](../profile-ssh/README.md)を
旧版 `68764bdc422cfb3dc7e1c9b87bad39da7b13dc96` の別の作業ツリーで実行する。
`OLD_BIN` にそこで作った `plain.bin` の絶対パス、
`BOOTSYNC` に同じ手順の通知対応デーモン `monitor/new` の絶対パスを指定する。
信頼できる無設定のラボ用イメージに限る。実機のダンプや鍵入りのイメージは使わない。
`UC_HEADERS`、`UC_UAPI`、`UC_LIB`、クロスコンパイラはそのまま使用する。
この測定を追加したコミットで実行する。履歴を浅く取得した場合は旧版も取得しておく。

```sh
set -eu
board=stamp
dir=linux/tools/profile-console
out=$(mktemp -d)
sh "$dir/build.sh" "$out/bin"
python3 -B "$dir/guest.py" "$board" "$OLD_BIN" "$out/bin" "$out/new.bin"
for version in old new; do
    image="$out/new.bin"
    if [ "$version" = old ]; then image="$OLD_BIN"; fi
    for run in 1 2 3; do
        python3 -B linux/tools/profile-bootsync/measure.py "$board" "$image" "$BOOTSYNC"
    done >"$out/samples-$version.txt"
done
taskset -c 2 sh "$dir/speed.sh" >"$out/handoff-ns.txt"
python3 -B "$dir/compare.py" "$board" "$out"
python3 -B tools/p4linux.py "$board" --mode console --image "$out/new.bin" --timeout 300
python3 -B "$dir/stress.py" "$board" ttyGS1 "$out/new.bin"
if [ "$board" = tab5 ]; then
    python3 -B "$dir/stress.py" "$board" tty1 "$out/new.bin"
fi
python3 -B linux/tests/test-console-wait.py
sh linux/tests/test-native-init.sh
sh linux/tests/test-tab5-kmsg-vt.sh
```

`guest.py` は旧 init が同一ツールチェーンの再ビルドと一致することを検証し、
init と inittab の当該端末行のみを差し替える。各起動で65秒待って50秒間測定する。
測定用シェルの開始・終了時の vsize をそれぞれ除き、
NOMMU プールの使用量と常駐 vsize 合計の一致、測定中のプロセス不変、
失敗・フォールバックなしを検算する。init、console-wait 以外の常駐は
新旧とも同じ名前、サイズ、個数が必要。

`speed.sh` はホストの空いている同一 CPU で実行する（上記の 2 は環境に合わせて変更）。
両方式とも同じ init の起動処理と同一のダミーシェルを使う。旧方式では
既存の console-wait を先に起動し、新方式では init が直接待つ。
各試行は新しい PTY を作り、待機表示後の最初の1文字の送信直前から
ダミーシェルの応答の受信までを CLOCK_MONOTONIC で測る。
その後に残りの文字を送り、受信内容と正常終了も検査する。
先に測る方式を毎回入れ替え、各100回を ns で出力する。
実機の入力やログインプロファイル、1秒の再起動待ちはこの区間に含めない。
