#!/usr/bin/env bash
set -euo pipefail

# Cross-compile static Windows x64 binaries from WSL2/Linux using MXE (Qt5 + MinGW-w64)
MXE_TARGET="${MXE_TARGET:-x86_64-w64-mingw32.static}"
QMAKE="${MXE_TARGET}-qmake-qt5"
CXX="${MXE_TARGET}-g++"
OUT_DIR="build-win64"

mkdir -p "${OUT_DIR}/plugins/EarthTestSynth.vst3/Contents/x86_64-win"

echo "[1/3] Building static ethdaw_gui.exe via ${QMAKE}..."
(cd "${OUT_DIR}" && "${QMAKE}" ../ethdaw_gui.pro && make -j"$(nproc)")

echo "[2/3] Building standalone ethdaw_cli.exe..."
"${CXX}" -std=c++17 -O2 -static -DNOMINMAX -Isrc -Ithird_party \
    src/core/json.cpp src/core/smf_io.cpp src/core/wav_io.cpp \
    src/core/flac_io.cpp src/core/audio_io.cpp src/core/project.cpp \
    src/vst3/vst3_scanner.cpp src/vst3/vst3_instrument.cpp \
    src/engine/builtin_synth.cpp src/engine/surround_panner.cpp \
    src/engine/midi_input.cpp src/engine/mixer_engine.cpp \
    src/engine/audio_output.cpp src/cli/ethdaw_cli.cpp \
    -o "${OUT_DIR}/ethdaw_cli.exe" -lwinmm -lole32 -lpthread

echo "[3/3] Building Windows VST3 test bundle EarthTestSynth.vst3..."
"${CXX}" -std=c++17 -O2 -shared -static-libgcc -static-libstdc++ -DNOMINMAX -Isrc \
    tests/mock_vst3_synth.cpp \
    -o "${OUT_DIR}/plugins/EarthTestSynth.vst3/Contents/x86_64-win/EarthTestSynth.vst3"

echo "Done! Outputs in ${OUT_DIR}/"
