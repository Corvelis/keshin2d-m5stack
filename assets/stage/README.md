# 演技素材 / Acting assets

`source/` のPNGと配置情報から、StopWatchとCoreS3の演技素材を生成します。リポジトリのルートで実行してください。

Run these commands from the repository root to build the StopWatch and CoreS3 acting assets from the PNGs and placement data in `source/`.

```sh
python3 -m pip install numpy Pillow
python3 tools/pack_acts.py
```

素材の出典とライセンス / Asset credits and licenses [日本語](../../THIRD_PARTY_NOTICES.md) · [English](../../THIRD_PARTY_NOTICES.en.md)
