cmake_minimum_required(VERSION 3.16)
project(ETHDAW_R1 VERSION 0.8.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(ETHDAW_BUILD_TESTS   "Build unit & integration tests" ON)
option(ETHDAW_BUILD_CLI     "Build CLI tool (ethdaw_cli)" ON)
option(ETHDAW_BUILD_GUI     "Build Qt GUI application (ethdaw_gui)" ON)
option(ETHDAW_USE_MINIAUDIO "Force miniaudio.h backend (auto-enabled if third_party/miniaudio.h exists)" OFF)

find_package(Threads REQUIRED)

# ---- Core Library (Step 1) ----
add_library(ethdaw_core STATIC
    src/core/json.cpp
    src/core/smf_io.cpp
    src/core/wav_io.cpp
    src/core/flac_io.cpp
    src/core/audio_io.cpp
    src/core/project.cpp
)
target_include_directories(ethdaw_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# ---- Mixing, Playback & VST3 Host Engine Library (Steps 2 & 6) ----
add_library(ethdaw_engine STATIC
    src/vst3/vst3_scanner.cpp
    src/vst3/vst3_instrument.cpp
    src/engine/builtin_synth.cpp
    src/engine/surround_panner.cpp
    src/engine/midi_input.cpp
    src/engine/mixer_engine.cpp
    src/engine/audio_output.cpp
)
target_include_directories(ethdaw_engine PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
target_link_libraries(ethdaw_engine PUBLIC ethdaw_core Threads::Threads)

if(ETHDAW_USE_MINIAUDIO OR EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/miniaudio.h")
    target_compile_definitions(ethdaw_engine PRIVATE ETHDAW_USE_MINIAUDIO=1)
endif()

if(UNIX AND NOT APPLE)
    target_link_libraries(ethdaw_engine PUBLIC ${CMAKE_DL_LIBS})
elseif(WIN32)
    target_link_libraries(ethdaw_engine PUBLIC winmm ole32)
endif()

foreach(tgt ethdaw_core ethdaw_engine)
    if(MSVC)
        target_compile_options(${tgt} PRIVATE /W4 /utf-8)
        target_compile_definitions(${tgt} PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
    else()
        target_compile_options(${tgt} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()

# ---- CLI Harness (Steps 2 & 6) ----
if(ETHDAW_BUILD_CLI)
    add_executable(ethdaw_cli src/cli/ethdaw_cli.cpp)
    target_link_libraries(ethdaw_cli PRIVATE ethdaw_engine)
endif()

# ---- Qt GUI Library & Application (Steps 3-5) ----
if(ETHDAW_BUILD_GUI)
    find_package(Qt5 COMPONENTS Widgets QUIET)
    if(NOT Qt5_FOUND)
        find_package(Qt6 COMPONENTS Widgets REQUIRED)
        set(QT_WIDGETS_TARGET Qt6::Widgets)
    else()
        set(QT_WIDGETS_TARGET Qt5::Widgets)
    endif()

    set(CMAKE_AUTOMOC ON)
    set(CMAKE_AUTORCC ON)
    add_library(ethdaw_ui STATIC
        src/ui/meter_widget.cpp
        src/ui/meter_widget.hpp
        src/ui/track_row_widget.cpp
        src/ui/track_row_widget.hpp
        src/ui/fx_chain_dialog.cpp
        src/ui/fx_chain_dialog.hpp
        src/ui/timeline_widget.cpp
        src/ui/timeline_widget.hpp
        src/ui/export_dialog.cpp
        src/ui/export_dialog.hpp
        src/ui/midi_session.cpp
        src/ui/midi_session.hpp
        src/ui/piano_roll_widget.cpp
        src/ui/piano_roll_widget.hpp
        src/ui/score_widget.cpp
        src/ui/score_widget.hpp
        src/ui/event_list_widget.cpp
        src/ui/event_list_widget.hpp
        src/ui/midi_editor_window.cpp
        src/ui/midi_editor_window.hpp
        src/ui/wave_session.cpp
        src/ui/wave_session.hpp
        src/ui/wave_editor_widget.cpp
        src/ui/wave_editor_widget.hpp
        src/ui/wave_editor_window.cpp
        src/ui/wave_editor_window.hpp
        src/ui/spectrogram_util.cpp
        src/ui/spectrogram_util.hpp
        src/ui/vst3_param_dialog.cpp
        src/ui/vst3_param_dialog.hpp
        src/ui/vst3_editor_window.cpp
        src/ui/vst3_editor_window.hpp
        src/ui/virtual_keyboard_widget.cpp
        src/ui/virtual_keyboard_widget.hpp
        src/ui/main_window.cpp
        src/ui/main_window.hpp
    )
    target_link_libraries(ethdaw_ui PUBLIC ethdaw_engine ${QT_WIDGETS_TARGET})
    if(MSVC)
        target_compile_options(ethdaw_ui PRIVATE /W4 /utf-8)
    else()
        target_compile_options(ethdaw_ui PRIVATE -Wall -Wextra -Wpedantic)
    endif()

    if(WIN32)
        add_executable(ethdaw_gui WIN32 src/ui/main_gui.cpp resources/ethdaw.rc resources/icons.qrc)
    else()
        add_executable(ethdaw_gui src/ui/main_gui.cpp resources/icons.qrc)
    endif()
    target_link_libraries(ethdaw_gui PRIVATE ethdaw_ui)
    if (MSVC)
        # ethdaw.rc already embeds RT_MANIFEST; the linker-generated
        # manifest would duplicate it (CVT1100).
        target_link_options(ethdaw_gui PRIVATE LINKER:/MANIFEST:NO)
    endif()
endif()

# ---- Tests & Mock VST3 Test Bundle ----
if(ETHDAW_BUILD_TESTS)
    enable_testing()
    add_executable(test_step1 tests/test_step1.cpp)
    target_link_libraries(test_step1 PRIVATE ethdaw_core)
    add_test(NAME step1_core_io COMMAND test_step1)

    add_executable(test_step2 tests/test_step2.cpp)
    target_link_libraries(test_step2 PRIVATE ethdaw_engine)
    add_test(NAME step2_mix_engine COMMAND test_step2)

    # Genuine binary-ABI VST3 test bundle: build/plugins/EarthTestSynth.vst3/Contents/<arch>/EarthTestSynth.<so|vst3>
    add_library(EarthTestSynth MODULE tests/mock_vst3_synth.cpp)
    target_include_directories(EarthTestSynth PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    if(WIN32)
        set(VST3_ARCH_DIR "x86_64-win")
        set(VST3_BIN_SUFFIX ".vst3")
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
        set(VST3_ARCH_DIR "aarch64-linux")
        set(VST3_BIN_SUFFIX ".so")
    else()
        set(VST3_ARCH_DIR "x86_64-linux")
        set(VST3_BIN_SUFFIX ".so")
    endif()
    set_target_properties(EarthTestSynth PROPERTIES
        PREFIX ""
        SUFFIX "${VST3_BIN_SUFFIX}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/build/plugins/EarthTestSynth.vst3/Contents/${VST3_ARCH_DIR}"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/build/plugins/EarthTestSynth.vst3/Contents/${VST3_ARCH_DIR}"
    )

    add_executable(test_step6 tests/test_step6.cpp)
    target_link_libraries(test_step6 PRIVATE ethdaw_engine)
    add_dependencies(test_step6 EarthTestSynth)
    add_test(NAME step6_vst3_host COMMAND test_step6 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

    add_executable(test_step8_win_compat tests/test_step8_win_compat.cpp)
    target_link_libraries(test_step8_win_compat PRIVATE ethdaw_engine)
    add_dependencies(test_step8_win_compat EarthTestSynth)
    add_test(NAME step8_win_utf8_compat COMMAND test_step8_win_compat WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

    if(ETHDAW_BUILD_GUI)
        add_executable(test_step4 tests/test_step4.cpp)
        target_link_libraries(test_step4 PRIVATE ethdaw_ui)
        add_test(NAME step4_midi_editors COMMAND test_step4)
        set_tests_properties(step4_midi_editors PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

        add_executable(test_step5 tests/test_step5.cpp)
        target_link_libraries(test_step5 PRIVATE ethdaw_ui)
        add_test(NAME step5_score_and_wave COMMAND test_step5)
        set_tests_properties(step5_score_and_wave PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

        add_executable(test_step7 tests/test_step7.cpp)
        target_link_libraries(test_step7 PRIVATE ethdaw_ui)
        add_dependencies(test_step7 EarthTestSynth)
        add_test(NAME step7_vst3_native_gui COMMAND test_step7 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(step7_vst3_native_gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
endif()
