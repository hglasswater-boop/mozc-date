# mozc-date 文脈モデル Windows 検証用

これは固定した変換候補を並べ替えるための検証ツールです。
**Windows IME には組み込まれません。MSI・自動更新・正式配布には使いません。**
既存の mozc-date、日付変換、辞書、レジストリには触りません。
入力履歴や実際の入力中の文字列は収集しません。

Windows x64 の CI でネイティブスコアラーをビルドし、10例を再生します。
Python 3.11+ と下記のモデルが必要です。モデルは同梱しません。
Windows PowerShell から実行する例:

```powershell
py -3 -X utf8 .\preview.py C:\Models\ggml-model-Q5_K_M.gguf --check
```

- モデル: [Miwa-Keita / Zenzai v3.2 Small Q5_K_M](https://huggingface.co/Miwa-Keita/zenz-v3.2-small-gguf/tree/ef3e66e3665fe6a19598e6578e9b88a994b647fd)
- モデルのライセンス: [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/)。この試作はモデルを改変しません。
- SHA-256: `29c223d4c23327b80fd13ebb5ab2555057a46317997d5da391584ffbef0db673`。検証ツールも実行前に照合します。
- スコアラーの出典: [KazumaProject](https://github.com/KazumaProject/kana-kanji-conversion-c-plus-plus/tree/f8af0c2e6a7538f83e7483e9171ebec04fd963a0) の MIT 実装を改変。候補ごとの左文脈を指定し、キャッシュは同一リクエスト内のみ再利用。llama.cpp は [azooKey forkの固定コミット](https://github.com/azooKey/llama.cpp/tree/88b97a47dc7f5892e2d5a6856fbe9cfe237f9e5c)。
- 候補と並び順の出典: [Windowsエンジン診断](https://github.com/hglasswater-boop/mozc-date/actions/runs/47586611086) の固定例から10件選択。候補生成、確定、キーから画面までの待ち時間をテストするものではありません。

## 正式版の公開判定

1. Windows TSFの通常の変換経路へ接続する。モデルまたはスコアラー不在・異常・タイムアウトなら従来候補をそのまま返す。モデルはローカルのみ。プライベートな入力欄、日付、ユーザー辞書、候補の読み範囲や確定先は変更しない。
2. 設定で待つ・待たないを切り替え、初期値は待つ。明示的な変換だけ待機し、通常入力や候補移動は止めない。タイムアウトした結果を確定後に適用しない。未キャッシュのSmallは既存の目標を超えるため、キャッシュとフォールバックを実測する。
3. Windows実機相当で候補順と確定、日付の完全同一性、待ち時間、前文の有無、オフライン、設定切り替えを検証する。モデル配布経路を決め、ライセンス表示・完全性確認・失敗時の復旧を実装する。
4. 本体のバージョンとインストーラーを同時に上げ、既存版から上書き更新した直後にAI変換を使えることをテストする。検証済みMSIとハッシュだけを正式タグ・自動更新へ出す。旧版またはAIオフへ戻せることも確認する。
