# Stamp P4 用 NOMMU プール検査

[測定の範囲と結果](../../tests/nommu-pool-2027-01-02.md)を参照。
リポジトリ直下で実行する。

```sh
dir=linux/tools/profile-pool
sh linux/tests/test-nommu-pool-probe.sh
python3 -B "$dir/verify.py" linux/tests/nommu-pool/exercise.txt
```

ホスト試験では Linux の mmap と munmap を使う。プールの統計値と経過時間は模擬し、
途中の拒否、フォールバック、断片化、統計の打ち切り、予約値の変更、
確保の失敗を挿入する。実時間での30分間の確認は別途必要。

## ゲスト

[クロス環境](../profile-bootsync/README.md)の `UC_HEADERS`、`UC_LIB`、`UC_UAPI` を設定し、
同じツールチェーンを使用する。信頼できる未設定の Stamp P4 M3-lab 用16 MiBイメージの
パスを `IMAGE` に設定する。実機のダンプや秘密鍵の入ったファイルは使用しない。
テスト用バイナリは本番イメージに組み込まない。

```sh
set -eu
dir=linux/tools/profile-pool
out=$(mktemp -d)
sh "$dir/build.sh" "$out"
python3 -B "$dir/guest.py" "$IMAGE" "$out/pool-probe" > "$out/exercise.txt"
python3 -B "$dir/verify.py" "$out/exercise.txt"
```

一時ディレクトリのコピーにだけ `::once:/pool-probe --exercise` を追加する。
8秒待った後、最小128 KiB の余裕を残して10周の確保・解放を行う。
空き合計は 2 MiB、連続空きは 1200 KiB を下限とし、設定値がさらに大きければそちらを採用する。
1周の要求は 4,095、491,520、4,097 バイト、次に中央の割り当てを解放して
12,289 バイトを要求する。最後に全て解放する。4 KiB ページで同時に最大123ページ。
確保前の統計と mmap は原子的ではない。並行負荷のない使い捨てゲストでのみ実行する。

`pool-probe` 単体は統計を1回読む。`--watch` は1秒ずつ計1,800回待つ読み取り専用の試験。
明示的な確保はしないが、試験プログラム自体のメモリは統計に含まれる。
既存のシリアル端末から試験専用イメージで使用する。出力は時系列の数値のみ。
完了には `pool complete 1800` と終了ステータス0の両方が必要。
待ち時間以外に読み出し・出力時間もかかる。サンプル間の瞬間的なピークは捉えられない。
`alloc_fail`、`system_alloc_fail`、`fallback`、`user_denied` のいずれかが
開始時点から非ゼロの場合も中止する。これは余裕のあるアイドル状態用の厳しい判定で、
利用者側の拒否が起こり得る #49 のシナリオ A には
[既存の負荷試験](../../tests/nommu-mem-harness.py)を使う。

## 常駐メモリの照合

[端末統合の測定](../profile-console/README.md)の入力イメージ新旧2個を用意し、
`OLD_BIN` と `NEW_BIN` に指定する。収録データとの混同を防ぐため SHA-256 を検査する。
`footprint.py` は各プロセスのバイナリの RAM | GOTPIC ヘッダーを読み、
BSS 末尾とスタックの合計を4 KiB 単位に切り上げた参考値と、3回の vsize を比較する。

```sh
python3 -B linux/tools/profile-pool/footprint.py "$OLD_BIN" "$NEW_BIN" linux/tests/console-init
```
