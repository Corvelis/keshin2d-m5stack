# Keshin2D for M5Stack

Keshin2Dのキャラクター描画を、M5Stack StopWatchとCoreS3版スタックチャン向けに移植したファームウェアです。 [Keshin2D 本家リポジトリ（rotejin/Keshin2D）](https://github.com/rotejin/Keshin2D)

日本語 | [English](README.en.md)

チワちゃん、あいろぐちゃん、クラゲちゃんで、自動デモ、指追従、26種類の表情、演技、手の身ぶり、チビ姿への変身、髪色の変更を試せます。 [Keshin2D v0.2.0](https://github.com/rotejin/Keshin2D/releases/tag/v0.2.0)

## 実機デモ

### StopWatch

https://github.com/user-attachments/assets/d4d53458-e53c-4231-86b6-7841db7e10d1

### スタックチャン（CoreS3）

https://github.com/user-attachments/assets/a6cf421d-e6f2-438d-8b21-0504b7ee95ce

### 演技デモ

**スタックチャン（CoreS3）**

https://github.com/user-attachments/assets/87ced51a-f920-4d1c-af85-acd57f679e15

**StopWatch**

https://github.com/user-attachments/assets/13b0787f-9dc1-4b29-9b6e-ac7e75e74d23

## 対応機種と書き込み

ビルド済みのファームウェアと書き込み手順は、リリースページにあります。 [GitHub Releases](https://github.com/Corvelis/keshin2d-m5stack/releases)

### ソースからビルドして書き込む

1. PCにPlatformIO Coreを用意します。[インストール方法](https://docs.platformio.org/en/latest/core/installation/index.html)
2. このリポジトリを取得し、展開したフォルダでターミナルを開きます。
3. 書き込む本体をデータ通信用USBケーブルで接続し、対応するコマンドを1つ実行します。

| 機種 | 書き込みコマンド |
| --- | --- |
| M5Stack StopWatch | `pio run -e stopwatch -t upload` |
| CoreS3版スタックチャン、M5Stack CoreS3 | `pio run -e cores3 -t upload` |

書き込みはブートローダーとパーティション表も更新します。現在のファームウェアやデータを残したい場合は、先にバックアップと復元方法を確認してください。`pio run` では両機種向けのビルドだけを実行できます。

## 操作

起動するとチワちゃんのデモが始まります。キャラクターに触れると指追従に切り替わり、顔と視線が指を追います。指を離すと自然に見回します。

| 操作 | 画面で操作 | StopWatchのボタン | スタックチャンの背面 |
| --- | --- | --- | --- |
| 自動デモと指追従を切り替える | 左の `Demo` / `Live` をタップ | 黄色を短押し | — |
| 表情を変える | 右の `Face` / 表情名をタップ | 青を1回 | — |
| キャラクターを切り替える | 右の `Face` / 表情名を長押し | 青をすばやく2回 | 1回タッチ |

表情を変えると指追従に切り替わります。キャラクターは自動デモ中でも指追従中でも切り替えられます。

### 演技モード

画面左下の `Demo` / `Live` またはStopWatchの黄色ボタンを長押しすると演技メニューが開きます。演技をタップすると再生され、終わると元のモードに戻ります。キャラクターに触れると演技を中断して指追従に切り替わります。

演技は `Close-up`（ガチ恋距離）、`Smug`（ドヤ）、`Peek`（ひょこっ）、`Cry`（大泣き）、`Shock`（仰天）、`Rage`（激怒）、`Wave`（手を振る）、`Raise hand`（挙手）の8種類です。 [Keshin2D v0.2.0](https://github.com/rotejin/Keshin2D/releases/tag/v0.2.0) · [Keshin2D Lab](https://github.com/rotejin/Keshin2D-lab)

| 選択肢 | 操作 |
| --- | --- |
| `Transform` / `Return form` | メニュー最上段でチビ姿に変身する、または通常の姿に戻る |
| `Hands` | ピースや指ハートなど13種類の身ぶり、またはマイクを持って歌う無音の `Sing demo` を再生。`Next` / `Previous` でページを切り替え |
| `Hair color` | 髪と眉の色を変更。`Original` で元の色に戻る |

## ライセンス

コードとあいろぐちゃんのオリジナル素材はMITです。[MITライセンス](LICENSE)

チワちゃんとクラゲちゃんの通常姿、チビ姿、手の絵には、ろてじんさんのKeshin2DのMITライセンス素材を使用しています。 [素材のライセンス](assets/chiwa/LICENSE) · [第三者の権利表示](THIRD_PARTY_NOTICES.md)
