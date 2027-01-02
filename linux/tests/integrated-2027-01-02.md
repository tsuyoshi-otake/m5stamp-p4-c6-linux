# Stamp P4 統合ゲスト試験

未設定の 16 MiB 結合イメージに RV32 の検証用実行ファイルを組み込み、
既存の Linux 7.2.11 SMP と ESP Emulator 1.7.0 で起動した。
このイメージはエミュレーター専用。今回のカーネルやブートシムの変更、
最終の Buildroot パッケージと実機のタイミングは対象外。

- 試験用イメージ SHA-256 は `898685a871775c9f4dde24a535c39560c601461ee1279e728b58b7928d278976`。
- console 試験に使った端末は ttyGS1。
- 通常起動、check、console、SDIO の各判定は成功。
- C6 は ESP-Hosted NG 1.0.6。カードの認識と相互転送を確認した。
  初回の hosted 試験は wlan0 生成前に失敗した。ブリッジの修正後は同じゲストで
  [SoftAP 開始と DHCP サーバー準備完了まで確認した](hosted-2027-01-02.md)。無線の実通信は未確認。
  起動完了、SDIO 成功、ループバックの測定だけでは Wi-Fi の合格にならない。

```sh
for mode in stock check console sdio hosted; do
    python3 tools/p4linux.py stamp --image "$IMAGE" --mode "$mode" --timeout 1100
done
```

実機試験では正式な Actions の検証用配布物を使い、そのビルド番号と
SHA-256、起動、Wi-Fi 再接続、DHCP 更新、時刻同期、SSH、USB 保存の結果を記録する。
過去のビルド結果を別の配布物の検証記録には使用しない。
