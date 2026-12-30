# 地 (Earth) [ETHDAW_R1]

Linux/Windows 対応の Qt 製 VST3 ホスト・マルチチャンネル DAW **「地（アース / Earth）」型番 `ETHDAW_R1`** です。
MIDI トラック（1トラック＝1CH）と 1〜8ch 波形トラックの混在、SMF インポート、VST3 ネイティブ GUI 埋め込み、MIDI 3 ビュー編集、フリーズ書き出しに対応します。

使い方の詳細は [ユーザーマニュアル](docs/USER_MANUAL_JA.md) を参照してください。

## 画面

![メインウィンドウ（再生中のトラックビュー）](docs/images/main_window.png)

## ビルド・検証手順

```bash
# CMake (Linux/WSL2 & Windows MinGW/MSVC)
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure

# Make (Linux/WSL2)
make all
make test

# GUI 起動（画面下部の仮想鍵盤＆MIDI入力バー、VSTボタンでネイティブGUI優先起動）
./build/ethdaw_gui ./build/test_proj_step6/project.ethdaw
```

## インストール（配布パッケージ）

* Linux: `ETHDAW_R1-0.8.0-Linux.tar.gz` を展開し、`ethdaw_gui` を実行してください（要 Qt6 Widgets ランタイム等）。
* Windows: `ETHDAW_R1-0.8.0-Setup.exe`（インストーラ）。Qt6 ランタイム DLL 同梱のため単体で動作します。

> 未署名バイナリのため、Windows では SmartScreen の警告（「Windows によって PC が保護されました」）が出る場合があります。その場合は「詳細情報」→「実行」を選択してください。

## 配布について（リリース）

GitHub Releases に Windows 向けインストーラと Linux 向け tarball を配布します。
ソースコードからの各自ビルドも可能です（上記「ビルド・検証手順」参照）。

## ライセンス
GNU General Public License v2.0 以降（GPL-2.0-or-later）。詳細は `LICENSE` を参照してください。
