CXX      ?= g++
MOC      ?= moc
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Isrc -Ithird_party
LDFLAGS  ?= -pthread -ldl

QT_CFLAGS := $(shell pkg-config --cflags Qt5Widgets 2>/dev/null)
QT_LIBS   := $(shell pkg-config --libs Qt5Widgets 2>/dev/null)

CORE_SRCS := \
	src/core/json.cpp \
	src/core/smf_io.cpp \
	src/core/wav_io.cpp \
	src/core/flac_io.cpp \
	src/core/audio_io.cpp \
	src/core/project.cpp

ENGINE_SRCS := \
	src/vst3/vst3_scanner.cpp \
	src/vst3/vst3_instrument.cpp \
	src/engine/builtin_synth.cpp \
	src/engine/surround_panner.cpp \
	src/engine/midi_input.cpp \
	src/engine/mixer_engine.cpp \
	src/engine/audio_output.cpp

UI_HDRS := \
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

UI_LIB_SRCS := \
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
	src/ui/main_window.cpp

BUILD_DIR   := build
CORE_OBJS   := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(CORE_SRCS))
ENGINE_OBJS := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(ENGINE_SRCS))
MOC_SRCS    := $(patsubst src/ui/%.hpp,$(BUILD_DIR)/moc_%.cpp,$(UI_HDRS))
MOC_OBJS    := $(patsubst %.cpp,%.o,$(MOC_SRCS))
UI_LIB_OBJS := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(UI_LIB_SRCS))

MOCK_VST3_SO := $(BUILD_DIR)/plugins/EarthTestSynth.vst3/Contents/x86_64-linux/EarthTestSynth.so

.PHONY: all gui test clean

all: $(BUILD_DIR)/test_step1 $(BUILD_DIR)/test_step2 $(BUILD_DIR)/test_step4 $(BUILD_DIR)/test_step5 $(BUILD_DIR)/test_step6 $(BUILD_DIR)/test_step7 $(BUILD_DIR)/test_step8_win_compat $(MOCK_VST3_SO) $(BUILD_DIR)/ethdaw_cli $(BUILD_DIR)/ethdaw_gui

gui: $(BUILD_DIR)/ethdaw_gui

$(MOCK_VST3_SO): tests/mock_vst3_synth.cpp src/vst3/vst3_abi.hpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -shared -fPIC tests/mock_vst3_synth.cpp -o $@

$(BUILD_DIR)/moc_%.cpp: src/ui/%.hpp
	@mkdir -p $(dir $@)
	$(MOC) -Isrc $< -o $@

$(BUILD_DIR)/ui/%.o: src/ui/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -fPIC $(QT_CFLAGS) -c $< -o $@

$(BUILD_DIR)/moc_%.o: $(BUILD_DIR)/moc_%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -fPIC $(QT_CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/test_step1: $(CORE_OBJS) tests/test_step1.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(CORE_OBJS) tests/test_step1.cpp -o $@

$(BUILD_DIR)/test_step2: $(CORE_OBJS) $(ENGINE_OBJS) tests/test_step2.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(CORE_OBJS) $(ENGINE_OBJS) tests/test_step2.cpp -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_step4: $(CORE_OBJS) $(ENGINE_OBJS) $(UI_LIB_OBJS) $(MOC_OBJS) tests/test_step4.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -fPIC $(QT_CFLAGS) $(CORE_OBJS) $(ENGINE_OBJS) $(UI_LIB_OBJS) $(MOC_OBJS) tests/test_step4.cpp -o $@ $(QT_LIBS) $(LDFLAGS)

$(BUILD_DIR)/test_step5: $(CORE_OBJS) $(ENGINE_OBJS) $(UI_LIB_OBJS) $(MOC_OBJS) tests/test_step5.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -fPIC $(QT_CFLAGS) $(CORE_OBJS) $(ENGINE_OBJS) $(UI_LIB_OBJS) $(MOC_OBJS) tests/test_step5.cpp -o $@ $(QT_LIBS) $(LDFLAGS)

$(BUILD_DIR)/test_step6: $(CORE_OBJS) $(ENGINE_OBJS) tests/test_step6.cpp $(MOCK_VST3_SO)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(CORE_OBJS) $(ENGINE_OBJS) tests/test_step6.cpp -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_step7: $(CORE_OBJS) $(ENGINE_OBJS) $(UI_LIB_OBJS) $(MOC_OBJS) tests/test_step7.cpp $(MOCK_VST3_SO)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -fPIC $(QT_CFLAGS) $(CORE_OBJS) $(ENGINE_OBJS) $(UI_LIB_OBJS) $(MOC_OBJS) tests/test_step7.cpp -o $@ $(QT_LIBS) $(LDFLAGS)

$(BUILD_DIR)/test_step8_win_compat: $(CORE_OBJS) $(ENGINE_OBJS) tests/test_step8_win_compat.cpp $(MOCK_VST3_SO)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(CORE_OBJS) $(ENGINE_OBJS) tests/test_step8_win_compat.cpp -o $@ $(LDFLAGS)

$(BUILD_DIR)/ethdaw_cli: $(CORE_OBJS) $(ENGINE_OBJS) src/cli/ethdaw_cli.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(CORE_OBJS) $(ENGINE_OBJS) src/cli/ethdaw_cli.cpp -o $@ $(LDFLAGS)

$(BUILD_DIR)/ethdaw_gui: $(CORE_OBJS) $(ENGINE_OBJS) $(UI_LIB_OBJS) $(MOC_OBJS) src/ui/main_gui.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -fPIC $(QT_CFLAGS) $(CORE_OBJS) $(ENGINE_OBJS) $(UI_LIB_OBJS) $(MOC_OBJS) src/ui/main_gui.cpp -o $@ $(QT_LIBS) $(LDFLAGS)

test: $(BUILD_DIR)/test_step1 $(BUILD_DIR)/test_step2 $(BUILD_DIR)/test_step4 $(BUILD_DIR)/test_step5 $(BUILD_DIR)/test_step6 $(BUILD_DIR)/test_step7 $(BUILD_DIR)/test_step8_win_compat $(MOCK_VST3_SO)
	./$(BUILD_DIR)/test_step1
	./$(BUILD_DIR)/test_step2
	QT_QPA_PLATFORM=offscreen ./$(BUILD_DIR)/test_step4
	QT_QPA_PLATFORM=offscreen ./$(BUILD_DIR)/test_step5
	./$(BUILD_DIR)/test_step6
	QT_QPA_PLATFORM=offscreen ./$(BUILD_DIR)/test_step7
	./$(BUILD_DIR)/test_step8_win_compat

clean:
	rm -rf $(BUILD_DIR)
