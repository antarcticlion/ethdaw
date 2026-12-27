# Qt5 qmake project file for static Windows cross-compilation with MXE on WSL2:
#   x86_64-w64-mingw32.static-qmake-qt5 ethdaw_gui.pro
#   make -j$(nproc)

QT       += core gui widgets
TARGET    = ethdaw_gui
TEMPLATE  = app
CONFIG   += c++17 release

INCLUDEPATH += src third_party

win32 {
    LIBS += -lwinmm -lole32
    RC_FILE = resources/ethdaw.rc
    DEFINES += NOMINMAX _CRT_SECURE_NO_WARNINGS
}
unix:!macx {
    LIBS += -lpthread -ldl
}

exists(third_party/miniaudio.h) {
    DEFINES += ETHDAW_USE_MINIAUDIO=1
}

HEADERS += \
    src/core/app_info.hpp \
    src/core/audio_buffer.hpp \
    src/core/audio_io.hpp \
    src/core/flac_io.hpp \
    src/core/json.hpp \
    src/core/midi_types.hpp \
    src/core/project.hpp \
    src/core/smf_io.hpp \
    src/core/types.hpp \
    src/core/utf8_path.hpp \
    src/core/wav_io.hpp \
    src/vst3/vst3_abi.hpp \
    src/vst3/vst3_scanner.hpp \
    src/vst3/vst3_instrument.hpp \
    src/engine/audio_output.hpp \
    src/engine/builtin_synth.hpp \
    src/engine/instrument.hpp \
    src/engine/midi_input.hpp \
    src/engine/mixer_engine.hpp \
    src/engine/surround_panner.hpp \
    src/ui/meter_widget.hpp \
    src/ui/track_row_widget.hpp \
    src/ui/timeline_widget.hpp \
    src/ui/export_dialog.hpp \
    src/ui/midi_session.hpp \
    src/ui/piano_roll_widget.hpp \
    src/ui/score_widget.hpp \
    src/ui/event_list_widget.hpp \
    src/ui/midi_editor_window.hpp \
    src/ui/wave_session.hpp \
    src/ui/wave_editor_widget.hpp \
    src/ui/wave_editor_window.hpp \
    src/ui/vst3_param_dialog.hpp \
    src/ui/vst3_editor_window.hpp \
    src/ui/virtual_keyboard_widget.hpp \
    src/ui/main_window.hpp

SOURCES += \
    src/core/json.cpp \
    src/core/smf_io.cpp \
    src/core/wav_io.cpp \
    src/core/flac_io.cpp \
    src/core/audio_io.cpp \
    src/core/project.cpp \
    src/vst3/vst3_scanner.cpp \
    src/vst3/vst3_instrument.cpp \
    src/engine/builtin_synth.cpp \
    src/engine/surround_panner.cpp \
    src/engine/midi_input.cpp \
    src/engine/mixer_engine.cpp \
    src/engine/audio_output.cpp \
    src/ui/meter_widget.cpp \
    src/ui/track_row_widget.cpp \
    src/ui/timeline_widget.cpp \
    src/ui/export_dialog.cpp \
    src/ui/midi_session.cpp \
    src/ui/piano_roll_widget.cpp \
    src/ui/score_widget.cpp \
    src/ui/event_list_widget.cpp \
    src/ui/midi_editor_window.cpp \
    src/ui/wave_session.cpp \
    src/ui/wave_editor_widget.cpp \
    src/ui/wave_editor_window.cpp \
    src/ui/vst3_param_dialog.cpp \
    src/ui/vst3_editor_window.cpp \
    src/ui/virtual_keyboard_widget.cpp \
    src/ui/main_window.cpp \
    src/ui/main_gui.cpp
