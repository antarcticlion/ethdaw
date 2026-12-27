# 地 (Earth) [ETHDAW_R1] アーキテクチャ＆仕様書

対象バージョン: `v1.0.0`

---

## 1. レイヤ構造とモジュール構成

本システムは Qt 依存を `src/ui/` のみに厳密隔離し、コア I/O・VST3 ホスト・マルチチャンネル MIX エンジンを純粋な C++17 ライブラリとして構築しています。

```text
ethdaw/
├── src/
│   ├── core/      # ethdaw_core (静的ライブラリ, 外部依存ゼロ)
│   │   ├── app_info.hpp       # アプリ名・型番 (ETHDAW_R1)・バージョン
│   │   ├── types.hpp          # Result, ChannelLayout, SpeakerMask (1..8ch), dB変換
│   │   ├── utf8_path.hpp      # Linux/Windows UTF-8 パス・fstream・getenv ラッパ
│   │   ├── audio_buffer.hpp   # 非インターリーブ 32-bit float AudioBuffer (1..8ch)
│   │   ├── json.{hpp,cpp}     # 自前 JSON パーサ／シリアライザ
│   │   ├── midi_types.hpp     # MidiEvent, MidiNote, TempoMap, MidiDocument
│   │   ├── smf_io.{hpp,cpp}   # SMF Format 0/1 読み書き, 1CH抽出 & 外科的書き戻し
│   │   ├── wav_io.{hpp,cpp}   # 1..8ch WAVE_FORMAT_EXTENSIBLE WAV (16/24/32f)
│   │   ├── flac_io.{hpp,cpp}  # ゼロ依存 RFC 9639 FLAC (16/24-bit, CRC-8/16, MD5)
│   │   ├── audio_io.{hpp,cpp} # マジックバイト判別付き WAV/FLAC 統合 I/O
│   │   └── project.{hpp,cpp}  # .ethdaw JSON プロジェクト永続化＆検証
│   ├── vst3/      # ethdaw_engine 内蔵 (ゼロ依存 VST3 バイナリ ABI ホスト層)
│   │   ├── vst3_abi.hpp       # Steinberg VST3 vtable/IID/struct ABI (Linux & Win32 COM)
│   │   ├── vst3_scanner.*     # .vst3 バンドル解決・dlopen/LoadLibraryExW スキャン
│   │   └── vst3_instrument.*  # IInstrument 実装, IEventList, IMidiMapping, IBStream
│   ├── engine/    # ethdaw_engine (マルチチャンネル MIX・音声/MIDI I/O)
│   │   ├── instrument.hpp     # IInstrument 抽象基底 (BuiltinSynth / Vst3Instrument 共通)
│   │   ├── builtin_synth.*    # 32ボイス・6プリセット内蔵ポリシンセ (CH10 ドラム対応)
│   │   ├── surround_panner.*  # 1..8ch 2D サラウンドパン & ITU-R BS.775-3 ダウンミキサー
│   │   ├── midi_input.*       # MidiStreamParser + ALSA RawMIDI/DevMIDI/WinMM 入力
│   │   ├── mixer_engine.*     # リアルタイム／オフライン共通ミキサー & ライブ試奏キュー
│   │   └── audio_output.*     # miniaudio / PulseAudio / ALSA / WinMM / Null 出力
│   ├── cli/       # ethdaw_cli (ヘッドレス検証・デモ生成・書き出し・VST3検査)
│   └── ui/        # ethdaw_ui + ethdaw_gui (Qt5/Qt6 Widgets)
│       ├── main_window.*           # メイン画面・トラック管理・トランスポート・VST3/MIDI統合
│       ├── track_row_widget.*      # MIX トラック行 (MIDI/Audio 混在)
│       ├── timeline_widget.*       # QPainter タイムライン
│       ├── meter_widget.*          # 1..8ch ピークメータ
│       ├── export_dialog.*         # WAV/FLAC/サラウンド書き出しダイアログ
│       ├── midi_session.*          # QUndoStack 統一 MIDI 編集セッション
│       ├── piano_roll_widget.*     # ピアノロール＋ベロシティレーン
│       ├── score_widget.*          # 五線譜スコア (大譜表/ト音/ヘ音)
│       ├── event_list_widget.*     # MIDI イベントリスト (インライン編集)
│       ├── midi_editor_window.*    # 3ビュー同時同期エディタウィンドウ
│       ├── wave_session.*          # QUndoStack 統一 1..8ch 波形編集セッション
│       ├── wave_editor_widget.*    # 3段ピークピラミッド高速波形ウィジェット
│       ├── wave_editor_window.*    # マルチチャンネル・ウェーブエディタ
│       ├── vst3_param_dialog.*     # VST3 汎用パラメータ＆.vststate ダイアログ
│       ├── vst3_editor_window.*    # X11EmbedWindowID / HWND + IPlugFrame + IRunLoop
│       └── virtual_keyboard_widget.* # 仮想ピアノ鍵盤＆外部 MIDI 接続バー
├── cmake/         # MXE Win64 CMake ツールチェーン
├── resources/     # Windows UTF-8 / PerMonitorV2 マニフェスト & RC
├── scripts/       # MXE クロスビルド / MSVC ネイティブビルドスクリプト
└── tests/         # Step 1〜8 全単体・結合テスト & 実 .vst3 テストプラグイン
```

---

## 2. `.ethdaw` プロジェクトフォーマット仕様（v1）

UTF-8 JSON 形式で、全アセットパスは `.ethdaw` ファイルの親ディレクトリからの相対パス（または絶対パス）として解決されます。

* `format_version`: 整数（現行 `1`）
* `name`, `sample_rate`, `ppqn`: プロジェクト基本情報
* `master_bus`: `{ layout, channels, channel_mask, volume_db }`
* `conductor`: `{ tempos[], time_signatures[], key_signatures[] }`
* `instruments[]`: `{ id, name, type ("builtin_synth"|"vst3"), plugin_path, class_id, state_file, preset_index }`
* `tracks[]`:
  * 共通: `{ id, kind ("midi"|"audio"), name, color_hex, volume_db, pan_x, pan_y, lfe_send_db, mute, solo }`
  * MIDI 固有: `{ midi_file, midi_channel (1..16), instrument_id }`
  * Audio 固有: `{ audio_file, channels (1..8), channel_layout, channel_mask, start_sample, trim_start_sample, trim_end_sample, fade_in_samples, fade_out_samples, clip_gain_db }`

---

## 3. マルチチャンネル規格・チャンネル順・ダウンミックス

Microsoft `WAVE_FORMAT_EXTENSIBLE` および RFC 9639 FLAC の標準チャンネル順を採用しています。

| レイアウト | ch 数 | Speaker Mask | チャンネル配列 |
|---|---:|---|---|
| `mono` | 1 | `0x0004` | `C` |
| `stereo` | 2 | `0x0003` | `L, R` |
| `5.0` | 5 | `0x0037` | `L, R, C, Ls, Rs` |
| `5.1` | 6 | `0x003F` | `L, R, C, LFE, Ls, Rs` |
| `7.0` | 7 | `0x0637` | `L, R, C, Ls, Rs, Lrs, Rrs` |
| `7.1` | 8 | `0x063F` | `L, R, C, LFE, Ls, Rs, Lrs, Rrs` |

* **FLAC チャンネルマスク保持**: `VORBIS_COMMENT` ブロックへ `WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0xXXXX` を自動記録・復元。
* **ITU-R BS.775-3 ステレオダウンミックス**: `C` を `-3.0 dB` (`0.7071`)、`Ls/Rs` および `Lrs/Rrs` を `-3.0 dB` で `L/R` へ加算（LFE オプション加算可）。

---

## 4. VST3 ホスト ABI および状態ファイル（`.vststate`）仕様

### 4.1 プラットフォーム互換 ABI (`vst3_abi.hpp`)
* **呼び出し規約**: Windows は `__stdcall`、Linux/POSIX は標準 C++ ABI。
* **TUID バイト順**: Windows (`ETH_VST3_COM_COMPATIBLE=1`) は COM `GUID` 形式（Data1 32bit LE, Data2/Data3 16bit LE, Data4 64bit BE）、Linux/POSIX はビッグエンディアン 16 バイト配列。
* **構造体アラインメント**: `#pragma pack(push, 8)` により Steinberg SDK `falignpush.h` と一致。
* **GUI 埋め込み**:
  * Linux: `X11EmbedWindowID` + `IPlugFrame` + `Linux::IRunLoop`（`QTimer` / `QSocketNotifier` 駆動）。
  * Windows: `HWND` + `IPlugFrame`（`LoadLibraryExW(..., LOAD_WITH_ALTERED_SEARCH_PATH)`）。

### 4.2 `.vststate` バイナリエンベロープ (`ETHV3ST`)
シングルコンポーネント／分離コントローラ双方の状態を単一ファイルへ保存する独自エンベロープを採用しています（生 `IComponent::getState` バイナリの読み込みにもフォールバック対応）。

| オフセット | サイズ | 内容 |
|---|---|---|
| `0` | 8 B | マジック `"ETHV3ST\0"` |
| `8` | 4 B | `comp_len` (uint32 LE) |
| `12` | `comp_len` B | `IComponent::getState(IBStream*)` の生バイト列 |
| `12 + comp_len` | 4 B | `ctrl_len` (uint32 LE、シングルコンポーネント時は `0`) |
| `16 + comp_len` | `ctrl_len` B | `IEditController::getState(IBStream*)` の生バイト列 |

---

## 5. テストスイート一覧

| テストバイナリ | 検証内容 |
|---|---|
| `test_step1` | JSON、SMF Format 1 往復＆1CH 抽出・外科的書き戻し、1〜8ch WAV/FLAC（CRC/MD5 破損検知含む）、`.ethdaw` |
| `test_step2` | 内蔵シンセ DFT 440 Hz／サステイン／CH10 ドラム、2D サラウンドパン＆ダウンミックス、5.1ch MIX、リアルタイム vs オフライン bit-exact 一致 |
| `test_step4` | ピアノロール↔イベントリスト即時同期、`QUndoStack` Undo/Redo、ライブ音声反映、SMF 対象 CH 外科的書き戻し |
| `test_step5` | MIDI 3 ビュー同時同期（スコア大譜表/ト音/ヘ音含む）、5.1ch ウェーブエディタ（DC/リンク正規化/無音/トリム/フェード/Undo/Redo/FLAC 保存） |
| `test_step6` | 実 `.vst3` バンドル (`EarthTestSynth.vst3`) スキャン、サンプル正確 440 Hz DFT、`IMidiMapping` CC74/PitchBend、`.vststate` 往復、5.1ch WAV/FLAC バウンス、欠損時フォールバック |
| `test_step7` | ネイティブ `IPlugView` + `IPlugFrame` + `Linux::IRunLoop`（タイマー/POSIX pipe FD/プラグイン主導リサイズ/制約クランプ/再オープン）、`MainWindow` 優先起動＆フォールバック、`MidiStreamParser`＋POSIX pipe 経由の停止中 VST3 試奏（440 Hz DFT） |
| `test_step8_win_compat` | Windows COM FUID バイト順・VST3 UTF-16 日本語文字列往復、日本語 UTF-8 パスによる `.ethdaw`/SMF/5.1 FLAC/VST3/`.vststate`/5.1 WAV 一気通貫検証 |
