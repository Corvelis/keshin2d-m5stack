# モデル素材 / Model assets

このフォルダにある両機種のモデル素材は、PlatformIOでのビルドにそのまま使えます。モデル素材を差し替える場合は、26表情のK2D8モデル（`.k2d`）、手の素材（`.hands`）、演技用の顔素材（任意の `.faces`）を用意し、以下のコマンドで両機種用のファイルを生成します。

PlatformIO uses the model bundles in this directory directly. To replace the model assets, provide 26-expression K2D8 models (`.k2d`), gesture art (`.hands`), and optional acting face art (`.faces`), then run the following commands to generate bundles for both devices.

```sh
python3 -m pip install numpy Pillow
python3 tools/pack_upstream.py path/to/model-exports assets/upstream
```

[素材のライセンス](../../THIRD_PARTY_NOTICES.md) · [Asset licenses](../../THIRD_PARTY_NOTICES.en.md)
