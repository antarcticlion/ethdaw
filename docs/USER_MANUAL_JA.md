# 地 (Earth) [ETHDAW_R1] ユーザーマニュアル

対象バージョン: `v0.8.1`

---

## 1. 概要とプロジェクト構成

**地 (Earth) [ETHDAW_R1]** は、MIDI シーケンス・マルチチャンネル波形（1〜8ch）・VST3 インストゥルメントを統合して扱う DAW です。

プロジェクトファイル（`.ethdaw`）はアセット分離型を採用しており、以下のようなディレクトリ構成で管理されます。

```text
my_song/
├── project.ethdaw              # トラック構成・ミキサー・テンポ・音源割当 (JSON)
└── assets/
    ├── midi/
    │   └── song.mid            # 標準 MIDI ファイル (SMF Format 0/1)
    ├── audio/
    │   ├── vocal_mono.wav      # 1ch〜8ch WAV (PCM16/24, Float32)
    │   └── bed_5_1.flac        # 1ch〜8ch FLAC (16/24-bit)
    └── states/
        └── inst_vst3_1.vststate # VST3 プラグインのバイナリ状態保存ファイル
```

* 1 つの `.mid` ファイルを複数の MIDI トラック（例: CH1 Lead / CH2 Bass / CH10 Drums）で共有できます。
* 日本語を含むフォルダ名・ファイル名も Linux / Windows 双方でそのまま利用できます。

---

## 0. Getting Started（はじめの一歩）

EthdawとSurfGMを入れて、SMFを鳴らしてWAVに書き出すまでの一連の流れです。

### 手順1: Ethdawをインストールする

* **Windows**: GitHubリポジトリ `antarcticlion/ethdaw` の Releases から `ETHDAW_R1-Setup.exe` をダウンロードしてインストールします（未署名ビルドのため、警告が出る場合があります。詳細はREADMEの「配布について」参照）。
* **Linux**: Releases の `ETHDAW_R1-0.8.0-Linux.tar.gz` を展開し、`ethdaw_gui` を起動します（またはソースからビルド。README「ビルド・検証手順」参照）。

### 手順2: SurfGM（音源）をインストールする

* **Windows**: GitHubリポジトリ `antarcticlion/surfgm` の Releases から `SURFGM_R1-Setup.exe` をダウンロードしてインストールします（同梱の `MuseScore_General.sf2` が自動で探索されます）。
* **Linux**: SurfGM のソースを `./build.sh` でビルドし、生成された `SURFGM_R1.vst3` を `~/.vst3/` へコピーします。サウンドフォント `MuseScore_General.sf2` を音源の探索先（または環境変数 `SURFGM_SOUNDFONT` で指定した場所）に置いてください。

### 手順3: VST3をスキャンして楽器登録する

Ethdaw の `VST3` メニューから `Scan System VST3 Paths`（標準パスを走査）または `Scan VST3 Folder...`（任意フォルダを再帰走査）を実行します。SurfGM が `[VST3] Surface (SURFGM_R1)` としてトラックの音源コンボボックスに現れれば登録完了です。

### 手順4: SMFを読み込む

`File -> Open &SMF as Project...` で `.mid` ファイルを選択します。Format 0（1トラックに全CH格納）は1トラック＝1CHに分割され、Format 1はトラックごとに1CHへ展開されて MIDI トラックが自動生成されます。

全トラックにまとめてSurfGMを割り当てるには、MIXトラックビューのヘッダー右側のコンボでSurfGMを選び、`全トラックへ適用` ボタンを押します。

### 手順5: 再生して確認する

`Play` ボタンで再生します。各トラック行のバンク／パッチ表示（例：`P31: Grand Piano`）が曲の進行に合わせて切り替われば成功です。ドラム（CH10）はSurfGM側でドラムセットへ解決されます。

### 手順6: トラック個別にWAVへ書き出す（フリーズ）

書き出したいトラック行の `FRZ` ボタンを押すと、プログレスバー表示付きでそのトラックだけがオフライン書き出しされます。完了すると、元のトラック直下にミュートされたWAVEトラック（`○○ (frozen)`、実体は `assets/audio/frozen/` 配下のWAV）が挿入され、元のMIDIトラックはミュートされます。プロジェクトを保存（`Ctrl+S`）すると挿入結果が記録されます。

### 手順7: 全体をWAVへ書き出す

`File -> Export WAV / FLAC...`（`Ctrl+E`）で書き出しダイアログを開きます。

* **Format**: WAV 24/16-bit PCM、WAV 32-bit float、FLAC 24/16-bit から選択。
* **Track**: `All Tracks`（全体）または個別トラック（このダイアログからも単体書き出しが可能）。
* **Stereo Downmix / Tail / Soft Limiter / Peak Normalize**: 必要に応じて設定。
* `Export` ボタンを押すと進捗が左下に赤字で表示され、完了すると指定ファイルへ書き出されます。

---

## 2. メインウィンドウの操作

### 2.1 メニューバー
* **File**
  * `New Project (Ctrl+N)`: 新規ステレオプロジェクトを作成。
  * `Open .ethdaw... (Ctrl+O)`: 既存の `.ethdaw` プロジェクトを開く。
  * `Save (Ctrl+S)` / `Save As...`: プロジェクトを保存。編集済みの MIDI（SMF 対象チャンネルのみ）・波形（WAV/FLAC）・全 VST3 状態（`.vststate`）も一括書き戻しされます。
  * `Create 5.1 Demo Project...`: 5.1ch デモプロジェクトを指定フォルダへ自動生成して開く。
  * `Open &SMF as Project...`: 標準MIDIファイル（SMF）をプロジェクトとして開く（Format 0は1トラック＝1CHに分割され、Format 1はトラックごとに1CHへ展開されます）。
  * `Import SMF Tracks...`: SMFのトラックを既存プロジェクトへ追加。
  * `Export WAV / FLAC... (Ctrl+E)`: マスター出力をオフライン書き出し。
* **Track**
  * `Add MIDI Track (1CH + Instrument)...`: MIDI トラックを追加。
  * `Add Audio Track (WAV / FLAC)...`: 1〜8ch 音声ファイルを波形トラックとして追加。
  * `Render MIDI Tracks to Audio (Freeze)...`: 全MIDIトラックを1トラックずつ波形へ書き出し、下にミュートしたWAVEトラックを追加して元のMIDIトラックをミュートします（重いプラグインの負荷軽減用）。
* **VST3**
  * `Load VST3 Plugin (.vst3)...`: 任意の `.vst3` バンドルまたはバイナリを登録。
  * `Scan VST3 Folder...`: 指定フォルダ配下の VST3 インストゥルメントを再帰スキャン。
  * `Scan System VST3 Paths`: OS 標準パス（`~/.vst3`, `/usr/local/lib/vst3`, `/usr/lib/vst3`, Windows Common Files/VST3, `ETHDAW_VST3_PATH`）をスキャン。
  * `Save All VST3 States (.vststate)`: プロジェクト内の全 VST3 音源の状態を保存。
* **View**
  * `Zoom In / Out Timeline`: タイムラインの時間軸ズーム。
  * `Virtual Keyboard / MIDI Input (Ctrl+K)`: 画面下部の仮想鍵盤＆MIDI 入力バーの表示切替。

### 2.2 トランスポートバー＆マスターバス
* **Play / Pause / Stop / Loop**: 再生制御とプロジェクト全体ループの ON/OFF（曲の終わりで止まった場合は停止状態へ戻ります）。
* **位置ジャンプボタン**: `先頭` / `前の小節` / `次の小節` / `曲の最後` でカーソルを移動。`ビューをカーソルへ` で表示位置をカーソルへ移動。タイムラインは再生中にカーソルを追従します。
* **ルーラー固定**: 小節番号と秒（5秒ごと）のルーラーは画面上部に固定され、上下スクロールしても消えません。
* **Master Bus コンボボックス**: プロジェクトのマスター出力チャンネル構成を `Mono (1ch)` / `Stereo (2ch)` / `5.0 (5ch)` / `5.1 (6ch)` / `7.0 (7ch)` / `7.1 (8ch)` からリアルタイムに切替可能。
* **右端 MASTER BUS ストリップ**: 最大 8ch（`L, R, C, LFE, Ls, Rs, Lrs, Rrs`）の縦ピークメータとマスターフェーダー（-60.0〜+6.0 dB）。
* ステレオ再生環境で 5.1ch / 7.1ch プロジェクトを再生する場合は、自動的に ITU-R BS.775-3 ダウンミックスでステレオモニタリングされます。

### 2.3 MIX トラックビュー
各トラック行では以下を操作できます。
* **共通**: `M`（Mute）、`S`（Solo）、`▶1`（単体再生＝このトラックだけ鳴らす）、`x`（トラック削除）、音量スライダー（-60.0〜+6.0 dB）、2D サラウンドパン（左：L/R、右：Rear/Front）、トラックピークメータ。トラック行左端の色バーを上下ドラッグするとトラック順序を変更できます。
* **MIDI トラック**: MIDI チャンネル番号（`CH1`〜`CH16`）、割り当て音源スロット選択（内蔵シンセ／`[VST3]`）、選択中の**バンク／パッチ表示**（対応音源のみ、例：`P31: Grand Piano`）、`+` ボタン（同じチャンネルへ楽器を追加登録。各楽器行の `EP` ボタンでその楽器のパネルを開けます）、`VST` ボタン（音源 GUI / パラメータ起動）、`Edit` ボタン（MIDI 3 ビューエディタ起動）、`FX` ボタン（インサートエフェクトチェーン編集）、`FRZ` ボタン（このトラックだけ波形へ書き出してフリーズ。下にミュートしたWAVEトラックを挿入します）。
* **波形トラック**: ファイル名表示、`FX` ボタン（インサートエフェクトチェーン編集）、`Wave` ボタン（マルチチャンネル・ウェーブエディタ起動）。
* **ヘッダー右側**: 楽器コンボ＋`全トラックへ適用` ボタンで、選択した楽器を全MIDIトラックの1番目の楽器に一括登録できます。
* **Panel バー**: 起動中のVST3インストゥルメント／FXのパネル表示ON/OFFボタンが自動配置されます。

---

## 3. MIDI 3 ビューエディタ（ピアノロール・スコア・イベントリスト）

MIDI トラックの `Edit` ボタンで開きます。3 つのビューは単一の `MidiEditSession` と `QUndoStack` を共有しており、どのビューでの編集も即座に他ビュー・再生エンジン・タイムラインへ反映されます。

* **ツールバー**: `Undo (Ctrl+Z)` / `Redo (Ctrl+Y)`、`Tool`（`Select / Move`・`Draw Note`）、`Snap`（`1/4`〜`1/32`・`Free`）、`Clef`（スコア譜表：`Grand` 大譜表 / `Treble` ト音 / `Bass` ヘ音）、ズーム（`-` / `+`）、`View`（7 通りのレイアウト切替）、`Save SMF`。
* **ピアノロール（左上）**:
  * 左クリック選択、ドラッグで音高／時間移動、右端ドラッグでデュレーション伸縮。
  * `Draw Note` モードまたはダブルクリックでノート追加、右クリックまたは `Delete` で削除。
  * 下部ベロシティレーンをドラッグしてベロシティ編集。
* **スコア（左下）**:
  * 大譜表（C4 分割）／ト音記号／ヘ音記号で五線譜表示。調号・拍子記号・加線・臨時記号・音価別符頭＆符尾を描画。
  * ノートの縦ドラッグで音高移動、横ドラッグでタイミング移動、`Draw Note` / ダブルクリックで音符挿入、右クリック / `Delete` で削除。
* **イベントリスト（右）**:
  * NoteOn / NoteOff / CC / ProgramChange / PitchBend 等の全イベントを Tick・`Bar:Beat:Tick`・値で一覧表示し、テーブルのインライン編集・追加（`+ Note` / `+ CC` / `+ Prog` / `+ Bend`）・削除が可能。

---

## 4. マルチチャンネル・ウェーブエディタ（1〜8ch）

波形トラックの `Wave` ボタンで開きます。

* **表示**: モノラル（1ch）から 7.1ch（8ch）まで全チャンネルを縦積み・色分け表示。`Ctrl + マウスホイール` または `+` / `-` / `Fit` でカーソル位置基準ズーム（高倍率時はサンプル単位のポリライン表示）。
* **選択**: ドラッグで範囲選択、`Shift + クリック` で拡張、ダブルクリックで全選択、右クリックで選択解除（未選択時は全体を対象に処理）。
* **編集ツール（すべて最大 40 段の Undo/Redo 対応）**:
  * `Trim`: 選択範囲のみ残して前後をカット。
  * `Delete`: 選択範囲を削除して前後を詰める。
  * `Silence`: 選択範囲を無音化。
  * `Fade In` / `Fade Out`: リニアフェード適用。
  * `Norm -0.3dB`: 全チャンネル同一ゲイン（リンク正規化）で最大ピークを -0.3 dBFS に揃え、サラウンド定位バランスを維持。
  * `+3 dB` / `-3 dB`: ゲイン調整。
  * `Reverse`: 時間反転。
  * `DC Fix`: チャンネルごとの DC オフセットを除去。
* **保存**: `Save WAV/FLAC` で外部ファイルへ書き戻し。編集結果は保存前でもリアルタイム再生へ即時反映されます。

---

## 5. VST3 インストゥルメントの操作

1. `VST3` メニューから `.vst3` を登録し、MIDI トラックの音源コンボボックスで `[VST3] <プラグイン名>` を選択します。スキャンに失敗したプラグインは、失敗理由（読み込みエラー等）がステータスバー／ダイアログに表示されます。
2. トラックの `VST` ボタンを押すと、プラグインがネイティブ GUI (`IPlugView`) を提供している場合は埋め込みウィンドウ（Linux X11 / Windows HWND）が開きます。
3. ネイティブ GUI 上部の `Parameters...` ボタン（または GUI 非搭載プラグインの場合の自動フォールバック）から汎用パラメータダイアログを開き、全パラメータのスライダー編集・`Reset Defaults`・`.vststate` の保存／読み込みが行えます。
4. プロジェクトを開いた際に指定パスの `.vst3` が見つからない場合は、クラッシュせず警告を表示したうえで内蔵シンセへ安全にフォールバックします。
5. **FXチェーン**: トラック行の `FX` ボタン（およびツールバーの `Master FX`）で、VST3エフェクトをインサート接続できます（トラック側／マスター側）。追加楽器行の `EP` ボタンでも各楽器のパネルを開けます。

---

## 6. 仮想ピアノ鍵盤＆ハードウェア MIDI 入力

画面下部の `MIDI IN & VIRTUAL KEYBOARD` バーから、トランスポート再生中・停止中を問わず対象 MIDI トラックの音源（VST3／内蔵シンセ）をリアルタイム試奏できます。

* **Target**: 演奏信号を送る MIDI トラックを選択。
* **PC キーボード演奏**（鍵盤エリアをクリックしてフォーカス）:
  * 白鍵: `A` (C), `S` (D), `D` (E), `F` (F), `G` (G), `H` (A), `J` (B), `K` (C+1), `L` (D+1), `;` (E+1)
  * 黒鍵: `W` (C#), `E` (D#), `T` (F#), `Y` (G#), `U` (A#), `O` (C#+1), `P` (D#+1)
* **ハードウェア MIDI (`HW MIDI`)**: `Scan` で ALSA RawMIDI / `/dev/snd/midi*`（Linux）または WinMM MIDI ポート（Windows）を列挙し、`Connect` で接続。受信ノートは鍵盤上にリアルタイムハイライトされます。

---

## 7. 音声書き出し（Export）と CLI リファレンス

`File -> Export WAV / FLAC...` またはコマンドライン `ethdaw_cli` でオフラインバウンスを実行できます（書き出し中は左下に進捗が赤字で表示されます）。

トラック単体書き出し（フリーズ）はトラック行の `FRZ` ボタンから行います。プログレスバーを表示しながらそのトラックだけをオフライン書き出しし、完了すると元のトラックの下にミュートしたWAVEトラックが挿入され、元のMIDIトラックはミュートされます。全トラック分は `Track` メニューの `Render MIDI Tracks to Audio (Freeze)...` がまとめて行います。

```bash
# プロジェクト概要表示
ethdaw_cli info <project.ethdaw>

# 5.1ch / 7.1ch / stereo デモプロジェクト生成
ethdaw_cli create-demo <output_dir> [--layout=stereo|5.1|7.1]

# オフライン書き出し
ethdaw_cli export <project.ethdaw> -o <out.wav|out.flac> \
    [--format=auto|wav16|wav24|wav32f|flac16|flac24] \
    [--stereo-downmix] [--tail=1.0] [--normalize] [--limiter]

# CLI リアルタイム再生
ethdaw_cli play <project.ethdaw> [--backend=auto|miniaudio|pulse|alsa|winmm|null] [--seconds=0]

# VST3 スキャン & 情報表示
ethdaw_cli scan-vst3 [directory] [--instruments-only]
ethdaw_cli vst3-info <plugin.vst3> [--class-id=<hex>]
```
