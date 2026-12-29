# 地 (Earth) [ETHDAW_R1] — Step 1–7 (VST3 Native GUI & Real-time MIDI Input)

Linux/WSL2 をファーストターゲット、Windows ネイティブをセカンドターゲットとした Qt 製 VSTi 対応マルチチャンネル DAW **「地（アース / Earth）」型番 `ETHDAW_R1`** の **Step 1〜7** 実装です。

## 実装済みコンポーネント

- **Step 1 (`src/core/`) — コアモデル・アセット分離 `.ethdaw`・I/O**
  - アプリ名: 地 (Earth) / 型番: `ETHDAW_R1` / 独自アセット分離型プロジェクト形式: `.ethdaw`
  - 1〜8ch (`Mono`, `Stereo`, `5.0`, `5.1`, `7.0`, `7.1`) 非インターリーブ `AudioBuffer`
  - SMF Format 0/1 読み書き、`TempoMap`、1トラック＝1CH 抽出＆CH 単位の外科的書き戻し (`SmfIO::saveChannelToFile`)
  - 1〜8ch `WAVE_FORMAT_EXTENSIBLE` WAV / ゼロ依存 RFC 9639 FLAC (16/24-bit, CRC-8/CRC-16/MD5)
- **Step 2 (`src/engine/`, `src/cli/`) — マルチチャンネル MIX エンジン＆再生・書き出し**
  - 32ボイス・6プリセット内蔵ポリシンセ（CH10 ドラムキット・サンプル正確トリガ対応）
  - 2D サラウンドパン＆ ITU-R BS.775-3 ステレオダウンミキサー
  - リアルタイム／オフライン共通 32-bit float ミキサー、`miniaudio` / PulseAudio / ALSA / WinMM / Null 再生、`ethdaw_cli`
- **Step 3 (`src/ui/`) — Qt5/Qt6 メイン UI**
  - **MIX トラックビュー**: MIDI トラック（1CH＋1音源＋`VST`/`Edit` ボタン）と波形トラック（1ファイル 1〜8ch）の混在一覧、Vol/Pan X・Y/M/S/ライブピークメータ
  - **タイムライン & マスターバス**: `QPainter` タイムライン、1〜8ch 縦メータ、WAV/FLAC 書き出しダイアログ
- **Step 4 & Step 5 (`src/ui/`) — MIDI 3 ビューエディタ & マルチチャンネル・ウェーブエディタ**
  - `MidiEditSession` + `QUndoStack` による **ピアノロール・スコア（大譜表/ト音/ヘ音）・イベントリスト** の 3 ビュー同時表示＆完全即時同期
  - 1〜8ch 縦積み表示・3段階ピークピラミッド高速ズーム・範囲編集（Trim/Delete/Silence/Fade/リンク Normalize/±3 dB/Reverse/DC 除去）・Undo/Redo 対応の **ウェーブエディタ**
- **Step 6 (`src/vst3/`, `src/ui/vst3_param_dialog.*`, `tests/mock_vst3_synth.cpp`) — VST3 ホスト統合**
  - Steinberg VST3 バイナリ ABI 準拠のゼロ依存ホスト層（外部 SDK 不要、Linux `.vst3` および Windows `.vst3` 対応）
  - `Vst3Scanner` / `Vst3Instrument`: シングル・分離コントローラ両対応、`IConnectionPoint`、サンプル正確 `IEventList`、`IMidiMapping`、`IBStream` `.vststate` 永続化、欠損時フォールバック
- **Step 7 (`src/ui/vst3_editor_window.*`, `src/engine/midi_input.*`, `src/ui/virtual_keyboard_widget.*`) — VST3 ネイティブ GUI 埋め込み＆リアルタイム MIDI 入力**
  - **VST3 ネイティブ GUI 埋め込み (`Vst3EditorWindow`)**: Linux X11 (`X11EmbedWindowID`) / Windows (`HWND`) の `IPlugView` + `IPlugFrame` + `Linux::IRunLoop`（`QTimer`＋`QSocketNotifier` FD 監視）。MIDI トラックの `VST` ボタンでネイティブ GUI を優先起動し、GUI 非搭載プラグインや BuiltinSynth は汎用 `Vst3ParamDialog` へ自動フォールバック。
  - **リアルタイム MIDI 入力 (`MidiInputManager`, `MidiStreamParser`, `VirtualKeyboardWidget`)**: ゼロ依存 `dlopen("libasound.so.2")` ALSA RawMIDI / `/dev/snd/midi*` / Windows WinMM 入力と、クリック＆PC キーボード (`A`〜`;`, `W`〜`P`) で演奏可能な 2.5 オクターブ仮想鍵盤。トランスポート停止中でもライブ試奏可能。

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

## 配布について（リリース／未署名）

GitHub Releases に Windows 向けインストーラと Linux 向け tarball を配布します。
ソースコードからの各自ビルドも可能です（上記「ビルド・検証手順」参照）。

> **注意（警告が表示される場合があります）**: 配布バイナリにはコード署名
> （Authenticode）が付いていないため、Windows の SmartScreen やウイルス対策
> ソフト（ESET 等）が署名なしの汎用インストーラを誤検知して警告・隔離する
> ことがあります。検出名が出てもマルウェアではありません。隔離された場合は、
> ウイルス対策ソフトのメーカーに検体を送付して誤検知の解消を報告してください。
