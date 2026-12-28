#include "ui/main_window.hpp"
#include "ui/export_dialog.hpp"

#include "core/app_info.hpp"
#include "core/utf8_path.hpp"
#include "core/audio_io.hpp"
#include "core/smf_io.hpp"
#include "engine/builtin_synth.hpp"

#include <QAction>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QScrollBar>
#include <QSplitter>
#include <QStatusBar>
#include <QToolBar>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <filesystem>

namespace fs = std::filesystem;

namespace ethdaw {

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    resize(1280, 740);
    setupMenus();
    setupTransportBar();
    setupCentralWorkspace();

    onNewProject();

    ui_timer_ = new QTimer(this);
    ui_timer_->setInterval(33); // ~30 Hz playhead & peak meter refresh
    connect(ui_timer_, &QTimer::timeout, this, &MainWindow::onUiTick);
    ui_timer_->start();
}

MainWindow::~MainWindow() {
    if (ui_timer_) ui_timer_->stop();
    midi_in_.close();
    closeAllEditors();
    engine_.stop();
    audio_out_.stop();
}

void MainWindow::closeAllEditors() {
    // NOTE: editor windows are parented to this MainWindow, so Qt's
    // QObject teardown may destroy them after these maps are gone.
    // Disconnect the destroyed()->erase() handlers first so a late
    // destruction can never touch a dead map (use-after-free).
    for (auto& kv : midi_editors_) {
        if (kv.second) {
            disconnect(kv.second, &QObject::destroyed, this, nullptr);
            kv.second->close();
            kv.second->deleteLater();
        }
    }
    midi_editors_.clear();
    for (auto& kv : midi_sessions_) {
        if (kv.second) kv.second->deleteLater();
    }
    midi_sessions_.clear();

    for (auto& kv : wave_editors_) {
        if (kv.second) {
            disconnect(kv.second, &QObject::destroyed, this, nullptr);
            kv.second->close();
            kv.second->deleteLater();
        }
    }
    wave_editors_.clear();
    for (auto& kv : wave_sessions_) {
        if (kv.second) kv.second->deleteLater();
    }
    wave_sessions_.clear();

    for (auto& kv : vst3_editors_) {
        if (kv.second) {
            disconnect(kv.second, &QObject::destroyed, this, nullptr);
            kv.second->detachView();
            kv.second->close();
            kv.second->deleteLater();
        }
    }
    vst3_editors_.clear();
}

void MainWindow::setupMenus() {
    auto* file_menu = menuBar()->addMenu("&File");
    file_menu->addAction("&New Project", this, &MainWindow::onNewProject, QKeySequence::New);
    file_menu->addAction("&Open .ethdaw...", this, &MainWindow::onOpenProject, QKeySequence::Open);
    file_menu->addAction("&Save", this, &MainWindow::onSaveProject, QKeySequence::Save);
    file_menu->addAction("Save &As...", this, &MainWindow::onSaveProjectAs, QKeySequence::SaveAs);
    file_menu->addSeparator();
    file_menu->addAction("Create 5.1 &Demo Project...", this, &MainWindow::onCreateDemoDialog);
    file_menu->addAction("&Export WAV / FLAC...", this, &MainWindow::onExportAudio, QKeySequence("Ctrl+E"));
    file_menu->addSeparator();
    file_menu->addAction("&Quit", this, &QWidget::close, QKeySequence::Quit);

    auto* trk_menu = menuBar()->addMenu("&Track");
    trk_menu->addAction("Add &MIDI Track (1CH + Instrument)...", this, &MainWindow::onAddMidiTrack);
    trk_menu->addAction("Add &Audio Track (WAV / FLAC)...", this, &MainWindow::onAddAudioTrack);

    auto* vst_menu = menuBar()->addMenu("V&ST3");
    vst_menu->addAction("&Load VST3 Plugin (.vst3)...", this, &MainWindow::onLoadVst3Plugin);
    vst_menu->addAction("Scan VST3 &Folder...", this, &MainWindow::onScanVst3Directory);
    vst_menu->addAction("Scan &System VST3 Paths", this, &MainWindow::onScanVst3DefaultPaths);
    vst_menu->addSeparator();
    vst_menu->addAction("Save All VST3 &States (.vststate)", this, &MainWindow::onSaveAllVst3States);

    auto* view_menu = menuBar()->addMenu("&View");
    view_menu->addAction("Zoom In Timeline", this, [this]() {
        timeline_->setPixelsPerSecond(timeline_->pixelsPerSecond() * 1.25);
    }, QKeySequence::ZoomIn);
    view_menu->addAction("Zoom Out Timeline", this, [this]() {
        timeline_->setPixelsPerSecond(timeline_->pixelsPerSecond() / 1.25);
    }, QKeySequence::ZoomOut);
    view_menu->addSeparator();
    toggle_kbd_act_ = view_menu->addAction("Virtual &Keyboard / MIDI Input", this, [this](bool checked) {
        setVirtualKeyboardVisible(checked);
    }, QKeySequence("Ctrl+K"));
    toggle_kbd_act_->setCheckable(true);
    toggle_kbd_act_->setChecked(true);
}

void MainWindow::setupTransportBar() {
    auto* tb = addToolBar("Transport");
    tb->setMovable(false);
    tb->setStyleSheet(
        "QToolBar { background: #202328; border-bottom: 1px solid #3A3F4B; spacing: 6px; padding: 4px 8px; }"
        "QPushButton { background: #343A44; color: #E8ECF2; border: 1px solid #4A5260; border-radius: 3px; padding: 3px 8px; font-weight: bold; }"
        "QPushButton:hover { background: #434B58; }"
        "QPushButton:checked { background: #2E86DE; color: white; }"
    );

    auto* brand_lbl = new QLabel(QString(" %1 ").arg(QString::fromUtf8(kAppDisplayName)), this);
    brand_lbl->setStyleSheet("color: #F5B041; font-weight: bold; font-size: 12px; padding-right: 6px;");
    tb->addWidget(brand_lbl);
    tb->addSeparator();

    play_btn_ = new QPushButton("Play", this);
    pause_btn_ = new QPushButton("Pause", this);
    stop_btn_ = new QPushButton("Stop", this);
    loop_btn_ = new QPushButton("Loop", this);
    loop_btn_->setCheckable(true);

    tb->addWidget(play_btn_);
    tb->addWidget(pause_btn_);
    tb->addWidget(stop_btn_);
    tb->addWidget(loop_btn_);
    tb->addSeparator();

    time_label_ = new QLabel("00:00.000  |  0 smp", this);
    time_label_->setStyleSheet("font-family: monospace; font-size: 13px; color: #67E6DC; padding: 0 8px;");
    time_label_->setMinimumWidth(155);
    tb->addWidget(time_label_);
    tb->addSeparator();

    tb->addWidget(new QLabel(" Master Bus: ", this));
    master_layout_combo_ = new QComboBox(this);
    master_layout_combo_->addItem("Mono (1ch)",   static_cast<int>(ChannelLayout::Mono));
    master_layout_combo_->addItem("Stereo (2ch)", static_cast<int>(ChannelLayout::Stereo));
    master_layout_combo_->addItem("5.0 (5ch)",    static_cast<int>(ChannelLayout::Surround50));
    master_layout_combo_->addItem("5.1 (6ch)",    static_cast<int>(ChannelLayout::Surround51));
    master_layout_combo_->addItem("7.0 (7ch)",    static_cast<int>(ChannelLayout::Surround70));
    master_layout_combo_->addItem("7.1 (8ch)",    static_cast<int>(ChannelLayout::Surround71));
    master_layout_combo_->setCurrentIndex(1);
    tb->addWidget(master_layout_combo_);

    auto* add_midi_btn = new QPushButton("+ MIDI", this);
    auto* add_wav_btn = new QPushButton("+ Audio", this);
    auto* export_btn = new QPushButton("Export", this);
    tb->addSeparator();
    tb->addWidget(add_midi_btn);
    tb->addWidget(add_wav_btn);
    tb->addWidget(export_btn);

    backend_label_ = new QLabel(" Audio: Idle ", this);
    backend_label_->setStyleSheet("color: #9AA4B2; font-size: 11px;");
    statusBar()->addPermanentWidget(backend_label_);

    connect(play_btn_, &QPushButton::clicked, this, &MainWindow::onPlay);
    connect(pause_btn_, &QPushButton::clicked, this, &MainWindow::onPause);
    connect(stop_btn_, &QPushButton::clicked, this, &MainWindow::onStop);
    connect(loop_btn_, &QPushButton::toggled, this, &MainWindow::onLoopToggled);
    connect(master_layout_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onMasterLayoutChanged);
    connect(add_midi_btn, &QPushButton::clicked, this, &MainWindow::onAddMidiTrack);
    connect(add_wav_btn, &QPushButton::clicked, this, &MainWindow::onAddAudioTrack);
    connect(export_btn, &QPushButton::clicked, this, &MainWindow::onExportAudio);
}

void MainWindow::setupCentralWorkspace() {
    auto* outer_root = new QWidget(this);
    auto* outer_vlay = new QVBoxLayout(outer_root);
    outer_vlay->setContentsMargins(0, 0, 0, 0);
    outer_vlay->setSpacing(0);

    auto* root = new QWidget(outer_root);
    auto* root_lay = new QHBoxLayout(root);
    root_lay->setContentsMargins(0, 0, 0, 0);
    root_lay->setSpacing(0);

    auto* splitter = new QSplitter(Qt::Horizontal, root);

    // ---- Left: MIX Track View ----
    auto* left_panel = new QWidget(splitter);
    auto* left_lay = new QVBoxLayout(left_panel);
    left_lay->setContentsMargins(0, 0, 0, 0);
    left_lay->setSpacing(0);

    auto* track_hdr = new QLabel("  MIX TRACK VIEW (MIDI 1CH + Audio N-ch)", left_panel);
    track_hdr->setFixedHeight(TimelineWidget::kRulerHeight);
    track_hdr->setStyleSheet("background: #242830; color: #C4CCD8; font-weight: bold; font-size: 10px; border-bottom: 1px solid #464C58;");
    left_lay->addWidget(track_hdr);

    track_scroll_ = new QScrollArea(left_panel);
    track_scroll_->setWidgetResizable(true);
    track_scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    track_scroll_->setStyleSheet("QScrollArea { background: #1E2126; border: none; }");

    track_list_container_ = new QWidget();
    track_list_layout_ = new QVBoxLayout(track_list_container_);
    track_list_layout_->setContentsMargins(0, 0, 0, 0);
    track_list_layout_->setSpacing(0);
    track_list_layout_->addStretch(1);
    track_scroll_->setWidget(track_list_container_);
    left_lay->addWidget(track_scroll_, 1);
    left_panel->setMinimumWidth(330);

    // ---- Center: Timeline ----
    timeline_scroll_ = new QScrollArea(splitter);
    timeline_scroll_->setWidgetResizable(false);
    timeline_scroll_->setStyleSheet("QScrollArea { background: #1C1F24; border: none; }");
    timeline_ = new TimelineWidget();
    timeline_scroll_->setWidget(timeline_);

    connect(track_scroll_->verticalScrollBar(), &QScrollBar::valueChanged,
            timeline_scroll_->verticalScrollBar(), &QScrollBar::setValue);
    connect(timeline_scroll_->verticalScrollBar(), &QScrollBar::valueChanged,
            track_scroll_->verticalScrollBar(), &QScrollBar::setValue);
    connect(timeline_, &TimelineWidget::seekRequested, this, [this](int64_t sample) {
        engine_.seekSample(sample);
    });

    splitter->addWidget(left_panel);
    splitter->addWidget(timeline_scroll_);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({350, 790});

    root_lay->addWidget(splitter, 1);

    // ---- Far Right: Master Bus Strip ----
    auto* master_panel = new QFrame(root);
    master_panel->setFixedWidth(136);
    master_panel->setStyleSheet("QFrame { background: #22262C; border-left: 1px solid #3C424E; }");
    auto* mlay = new QVBoxLayout(master_panel);
    mlay->setContentsMargins(6, 6, 6, 8);
    mlay->setSpacing(6);

    auto* mtitle = new QLabel("MASTER BUS", master_panel);
    mtitle->setAlignment(Qt::AlignCenter);
    mtitle->setStyleSheet("font-weight: bold; font-size: 11px; color: #67E6DC;");
    mlay->addWidget(mtitle);

    master_meter_ = new MeterWidget(MeterWidget::Orientation::Vertical, master_panel);
    mlay->addWidget(master_meter_, 1);

    master_vol_slider_ = new QSlider(Qt::Horizontal, master_panel);
    master_vol_slider_->setRange(-600, 60);
    master_vol_slider_->setValue(0);
    mlay->addWidget(master_vol_slider_);

    master_vol_label_ = new QLabel("0.0 dB", master_panel);
    master_vol_label_->setAlignment(Qt::AlignCenter);
    master_vol_label_->setStyleSheet("font-family: monospace; font-size: 11px; color: #E2E6EE;");
    mlay->addWidget(master_vol_label_);

    connect(master_vol_slider_, &QSlider::valueChanged, this, [this](int val) {
        float db = static_cast<float>(val) * 0.1f;
        master_vol_label_->setText(QString::number(db, 'f', 1) + " dB");
        project_.master_bus.volume_db = db;
        engine_.setMasterVolumeDb(db);
    });

    root_lay->addWidget(master_panel);
    outer_vlay->addWidget(root, 1);

    // ---- Bottom: Virtual Piano Keyboard & Hardware MIDI Input Bar ----
    virtual_keyboard_ = new VirtualKeyboardWidget(outer_root);
    outer_vlay->addWidget(virtual_keyboard_);

    connect(virtual_keyboard_, &VirtualKeyboardWidget::liveMidiEvent, this,
            [this](const QString& tid, const MidiEvent& ev) {
                startAudioDeviceIfNeeded();
                engine_.pushLiveMidiEvent(tid.toStdString(), ev);
            });
    connect(virtual_keyboard_, &VirtualKeyboardWidget::targetTrackChanged, this,
            [this](const QString& tid) {
                engine_.setLiveMonitorTrack(tid.toStdString());
            });
    connect(virtual_keyboard_, &VirtualKeyboardWidget::midiPortsRefreshRequested, this,
            &MainWindow::refreshMidiInputPorts);
    connect(virtual_keyboard_, &VirtualKeyboardWidget::midiPortConnectRequested, this,
            [this](const QString& pid) {
                Result r = midi_in_.openPort(pid.toStdString());
                if (!r) {
                    QMessageBox::warning(this, "MIDI Input", QString::fromStdString(r.error));
                } else {
                    startAudioDeviceIfNeeded();
                    virtual_keyboard_->setMidiStatusText("Connected: " + pid);
                    refreshMidiInputPorts();
                }
            });
    connect(virtual_keyboard_, &VirtualKeyboardWidget::midiPortDisconnectRequested, this,
            [this]() {
                midi_in_.close();
                virtual_keyboard_->setMidiStatusText("PC Keys: A-K / W-P");
                refreshMidiInputPorts();
            });

    midi_in_.setCallback([this](const MidiEvent& ev) {
        engine_.pushLiveMidiToMonitored(ev);
        QMetaObject::invokeMethod(this, [this, ev]() {
            if (virtual_keyboard_) virtual_keyboard_->mirrorExternalMidi(ev);
        }, Qt::QueuedConnection);
    });
    refreshMidiInputPorts();

    setCentralWidget(outer_root);
}

void MainWindow::onNewProject() {
    engine_.stop();
    project_ = Project{};
    project_.name = "Untitled";
    project_.sample_rate = 48000;
    project_.ppqn = 480;
    project_.master_bus = {ChannelLayout::Stereo, 2, kMaskStereo, 0.0f};
    project_.conductor.ppqn = 480;
    project_.conductor.ensureDefaults();

    for (int i = 0; i < BuiltinSynth::kNumPresets; ++i) {
        project_.instruments.push_back({
            "inst_builtin_" + std::to_string(i),
            BuiltinSynth::presetName(i),
            InstrumentType::BuiltinSynth, "", "", "", i
        });
    }
    current_project_path_.clear();
    reloadEngineAndUi();
}

bool MainWindow::openProjectFile(const QString& ethdaw_path) {
    engine_.stop();
    Project loaded;
    Result r = Project::loadFile(ethdaw_path.toStdString(), loaded);
    if (!r) {
        QMessageBox::critical(this, "Open Project Failed", QString::fromStdString(r.error));
        return false;
    }
    project_ = std::move(loaded);
    current_project_path_ = ethdaw_path.toStdString();
    reloadEngineAndUi();
    statusBar()->showMessage("Loaded: " + ethdaw_path, 4000);
    return true;
}

void MainWindow::onOpenProject() {
    QString path = QFileDialog::getOpenFileName(
        this, "Open Earth (ETHDAW_R1) Project", "",
        "Earth DAW Project (*.ethdaw *.qsdaw)");
    if (!path.isEmpty()) {
        openProjectFile(path);
    }
}

void MainWindow::onSaveProject() {
    if (current_project_path_.empty()) {
        onSaveProjectAs();
        return;
    }
    // Persist any dirty MIDI sessions back to their external SMF assets first
    for (auto& kv : midi_sessions_) {
        if (kv.second && kv.second->isDirty() && !kv.second->smfPath().empty()) {
            Result sr = kv.second->saveToSmf();
            if (!sr) {
                QMessageBox::warning(this, "SMF Writeback Warning", QString::fromStdString(sr.error));
            }
        }
    }
    for (auto& kv : wave_sessions_) {
        if (kv.second && kv.second->isDirty() && !kv.second->filePath().empty()) {
            Result wr = kv.second->saveToFile();
            if (!wr) {
                QMessageBox::warning(this, "Audio Writeback Warning", QString::fromStdString(wr.error));
            }
        }
    }
    Result vsr = engine_.saveAllVst3States();
    if (!vsr) {
        QMessageBox::warning(this, "VST3 State Save Warning", QString::fromStdString(vsr.error));
    }
    Result r = Project::saveFile(current_project_path_, project_);
    if (!r) {
        QMessageBox::critical(this, "Save Failed", QString::fromStdString(r.error));
    } else {
        statusBar()->showMessage("Saved: " + QString::fromStdString(current_project_path_), 3000);
    }
}

void MainWindow::onSaveProjectAs() {
    QString path = QFileDialog::getSaveFileName(
        this, "Save Earth (ETHDAW_R1) Project", "project.ethdaw",
        "Earth DAW Project (*.ethdaw)");
    if (path.isEmpty()) return;
    if (!path.endsWith(".ethdaw", Qt::CaseInsensitive)) path += ".ethdaw";
    current_project_path_ = path.toStdString();
    fs::path p = fsPathFromUtf8(current_project_path_);
    project_.base_dir = p.has_parent_path() ? utf8FromFsPath(p.parent_path().lexically_normal()) : ".";
    onSaveProject();
    updateWindowTitle();
}

bool MainWindow::createDemoProject(const QString& dir_path, ChannelLayout layout) {
    std::string dir = dir_path.toStdString();
    std::error_code ec;
    fs::create_directories(dir + "/assets/midi", ec);
    fs::create_directories(dir + "/assets/audio", ec);

    SmfFile smf;
    smf.format = 1;
    smf.ppqn = 480;
    SmfTrack cond;
    cond.events.push_back({0, MidiEventKind::Meta, 0, 0, 0, 0x51, {0x07, 0xA1, 0x20}});
    cond.events.push_back({0, MidiEventKind::Meta, 0, 0, 0, 0x58, {4, 2, 24, 8}});
    smf.tracks.push_back(cond);

    SmfTrack lead;
    lead.name = "Lead CH1";
    lead.events.push_back({0, MidiEventKind::ControlChange, 0, 7, 110, 0, {}});
    const uint8_t melody[8] = {60, 64, 67, 71, 72, 71, 67, 64};
    for (int i = 0; i < 8; ++i) {
        lead.events.push_back({i * 240, MidiEventKind::NoteOn, 0, melody[i], 105, 0, {}});
        lead.events.push_back({i * 240 + 210, MidiEventKind::NoteOff, 0, melody[i], 0, 0, {}});
    }
    smf.tracks.push_back(lead);

    SmfTrack bass;
    bass.name = "Bass CH2";
    bass.events.push_back({0, MidiEventKind::NoteOn, 1, 36, 115, 0, {}});
    bass.events.push_back({940, MidiEventKind::NoteOff, 1, 36, 0, 0, {}});
    bass.events.push_back({960, MidiEventKind::NoteOn, 1, 43, 115, 0, {}});
    bass.events.push_back({1900, MidiEventKind::NoteOff, 1, 43, 0, 0, {}});
    smf.tracks.push_back(bass);

    SmfTrack drums;
    drums.name = "Drums CH10";
    for (int b = 0; b < 4; ++b) {
        drums.events.push_back({b * 480, MidiEventKind::NoteOn, 9, 36, 120, 0, {}});
        drums.events.push_back({b * 480 + 60, MidiEventKind::NoteOff, 9, 36, 0, 0, {}});
        if (b == 1 || b == 3) {
            drums.events.push_back({b * 480, MidiEventKind::NoteOn, 9, 38, 110, 0, {}});
            drums.events.push_back({b * 480 + 60, MidiEventKind::NoteOff, 9, 38, 0, 0, {}});
        }
        drums.events.push_back({b * 480 + 240, MidiEventKind::NoteOn, 9, 42, 85, 0, {}});
        drums.events.push_back({b * 480 + 280, MidiEventKind::NoteOff, 9, 42, 0, 0, {}});
    }
    smf.tracks.push_back(drums);
    if (!SmfIO::writeFile(dir + "/assets/midi/demo.mid", smf)) return false;

    const uint32_t sr = 48000;
    AudioBuffer chime;
    chime.allocate(1, sr, sr, ChannelLayout::Mono, kMaskMono);
    for (size_t f = 0; f < sr; ++f) {
        double t = static_cast<double>(f) / sr;
        chime.channels[0][f] = static_cast<float>(0.35 * std::exp(-3.5 * t) * std::sin(2.0 * 3.141592653589793 * 880.0 * t));
    }
    if (!AudioIO::writeFile(dir + "/assets/audio/chime_mono.wav", chime, AudioFileFormat::WavPcm24)) return false;

    AudioBuffer bed;
    bed.allocate(6, sr * 2, sr, ChannelLayout::Surround51, kMask51);
    const double freqs[6] = {130.81, 196.00, 261.63, 65.41, 329.63, 392.00};
    for (uint32_t c = 0; c < 6; ++c) {
        for (size_t f = 0; f < sr * 2; ++f) {
            double t = static_cast<double>(f) / sr;
            double fade = std::min(1.0, t * 4.0) * std::min(1.0, (2.0 - t) * 4.0);
            bed.channels[c][f] = static_cast<float>(0.12 * fade * std::sin(2.0 * 3.141592653589793 * freqs[c] * t));
        }
    }
    if (!AudioIO::writeFile(dir + "/assets/audio/bed_5_1.flac", bed, AudioFileFormat::Flac24)) return false;

    Project proj;
    proj.name = "Earth (ETHDAW_R1) 5.1 Demo";
    proj.sample_rate = sr;
    proj.ppqn = 480;
    proj.master_bus = {layout, defaultChannelCount(layout), defaultChannelMask(layout), -1.0f};
    proj.conductor.ppqn = 480;
    proj.conductor.ensureDefaults();

    proj.instruments.push_back({"inst_lead", "Pluck Lead", InstrumentType::BuiltinSynth, "", "", "", 4});
    proj.instruments.push_back({"inst_bass", "Sub Bass",   InstrumentType::BuiltinSynth, "", "", "", 2});
    proj.instruments.push_back({"inst_drum", "Drum Kit",   InstrumentType::BuiltinSynth, "", "", "", 5});

    Track t1; t1.id = "trk_lead"; t1.kind = TrackKind::Midi; t1.name = "Lead CH1";
    t1.midi_file = "assets/midi/demo.mid"; t1.midi_channel = 1; t1.instrument_id = "inst_lead";
    t1.volume_db = -2.0f; t1.pan_x = -0.35f; t1.pan_y = 0.8f; t1.color_hex = "#4A90E2";
    proj.tracks.push_back(t1);

    Track t2; t2.id = "trk_bass"; t2.kind = TrackKind::Midi; t2.name = "Bass CH2";
    t2.midi_file = "assets/midi/demo.mid"; t2.midi_channel = 2; t2.instrument_id = "inst_bass";
    t2.volume_db = -1.0f; t2.lfe_send_db = -6.0f; t2.color_hex = "#9B59B6";
    proj.tracks.push_back(t2);

    Track t3; t3.id = "trk_drum"; t3.kind = TrackKind::Midi; t3.name = "Drums CH10";
    t3.midi_file = "assets/midi/demo.mid"; t3.midi_channel = 10; t3.instrument_id = "inst_drum";
    t3.color_hex = "#E67E22";
    proj.tracks.push_back(t3);

    Track t4; t4.id = "trk_chime"; t4.kind = TrackKind::Audio; t4.name = "Mono Chime";
    t4.audio_file = "assets/audio/chime_mono.wav";
    t4.channels = 1; t4.channel_layout = ChannelLayout::Mono; t4.channel_mask = kMaskMono;
    t4.start_sample = sr / 2; t4.pan_x = 0.6f; t4.pan_y = -0.5f; t4.volume_db = -3.0f; t4.color_hex = "#2ECC71";
    proj.tracks.push_back(t4);

    Track t5; t5.id = "trk_bed"; t5.kind = TrackKind::Audio; t5.name = "Surround 5.1 Bed";
    t5.audio_file = "assets/audio/bed_5_1.flac";
    t5.channels = 6; t5.channel_layout = ChannelLayout::Surround51; t5.channel_mask = kMask51;
    t5.volume_db = -4.0f; t5.color_hex = "#1ABC9C";
    proj.tracks.push_back(t5);

    std::string epath = dir + "/project.ethdaw";
    if (!Project::saveFile(epath, proj)) return false;
    return openProjectFile(QString::fromStdString(epath));
}

void MainWindow::onCreateDemoDialog() {
    QString dir = QFileDialog::getExistingDirectory(this, "Select Folder for Demo Project");
    if (!dir.isEmpty()) {
        createDemoProject(dir, ChannelLayout::Surround51);
    }
}

void MainWindow::onExportAudio() {
    engine_.pause();
    ExportDialog dlg(&engine_, this);
    dlg.exec();
}

void MainWindow::onAddMidiTrack() {
    QString smf_path = QFileDialog::getOpenFileName(this, "Select Standard MIDI File (or Cancel for empty)", "", "MIDI (*.mid *.midi)");
    Track t;
    t.id = "trk_midi_" + std::to_string(project_.tracks.size() + 1);
    t.kind = TrackKind::Midi;
    t.name = smf_path.isEmpty() ? ("MIDI Track " + std::to_string(project_.tracks.size() + 1))
                                : QFileInfo(smf_path).baseName().toStdString();
    t.midi_file = smf_path.toStdString();
    t.midi_channel = static_cast<uint8_t>((project_.tracks.size() % 16) + 1);
    if (project_.instruments.empty()) {
        project_.instruments.push_back({"inst_0", "Warm Poly Saw", InstrumentType::BuiltinSynth, "", "", "", 0});
    }
    t.instrument_id = project_.instruments.front().id;
    t.color_hex = "#4A90E2";
    project_.tracks.push_back(std::move(t));
    reloadEngineAndUi();
}

void MainWindow::onAddAudioTrack() {
    QString wav_path = QFileDialog::getOpenFileName(this, "Select Audio File (WAV / FLAC)", "", "Audio (*.wav *.flac)");
    if (wav_path.isEmpty()) return;

    AudioBuffer probe;
    Result r = AudioIO::readFile(wav_path.toStdString(), probe);
    if (!r) {
        QMessageBox::critical(this, "Load Audio Failed", QString::fromStdString(r.error));
        return;
    }

    Track t;
    t.id = "trk_audio_" + std::to_string(project_.tracks.size() + 1);
    t.kind = TrackKind::Audio;
    t.name = QFileInfo(wav_path).baseName().toStdString();
    t.audio_file = wav_path.toStdString();
    t.channels = static_cast<uint32_t>(probe.numChannels());
    t.channel_layout = probe.layout;
    t.channel_mask = probe.channel_mask;
    t.color_hex = "#2ECC71";
    project_.tracks.push_back(std::move(t));
    reloadEngineAndUi();
}

void MainWindow::onMasterLayoutChanged(int index) {
    if (index < 0) return;
    auto layout = static_cast<ChannelLayout>(master_layout_combo_->itemData(index).toInt());
    if (layout == project_.master_bus.layout) return;
    project_.master_bus.layout = layout;
    project_.master_bus.channels = defaultChannelCount(layout);
    project_.master_bus.channel_mask = defaultChannelMask(layout);
    reloadEngineAndUi();
}

MidiEditorWindow* MainWindow::openMidiEditor(const QString& track_id) {
    std::string sid = track_id.toStdString();
    Track* trk = project_.findTrack(sid);
    if (!trk || trk->kind != TrackKind::Midi) return nullptr;

    auto eit = midi_editors_.find(sid);
    if (eit != midi_editors_.end() && eit->second) {
        eit->second->show();
        eit->second->raise();
        eit->second->activateWindow();
        return eit->second;
    }

    MidiEditSession* session = nullptr;
    auto sit = midi_sessions_.find(sid);
    if (sit != midi_sessions_.end() && sit->second) {
        session = sit->second;
    } else {
        MidiDocument doc;
        if (!engine_.getMidiDocument(sid, doc)) {
            doc.ppqn = project_.ppqn;
            doc.channel = trk->midi_channel;
            doc.track_name = trk->name;
            doc.conductor = project_.conductor;
        }
        std::string resolved_smf = project_.resolveAssetPath(trk->midi_file);
        session = new MidiEditSession(sid, trk->name, doc, resolved_smf, this);
        midi_sessions_[sid] = session;

        // Live sync from Piano Roll / Event List -> MixerEngine & Timeline!
        connect(session, &MidiEditSession::documentChanged, this, [this, sid, session]() {
            engine_.updateMidiDocument(sid, session->document());
            timeline_->rebuildCache();
        });
    }

    auto* win = new MidiEditorWindow(session, this);
    midi_editors_[sid] = win;
    connect(win, &MidiEditorWindow::smfSaved, this, [this](const QString& tid, const QString& path) {
        if (Track* t = project_.findTrack(tid.toStdString())) {
            if (t->midi_file.empty()) {
                t->midi_file = path.toStdString();
            }
        }
        statusBar()->showMessage("SMF updated: " + path, 3500);
    });
    connect(win, &QObject::destroyed, this, [this, sid]() {
        midi_editors_.erase(sid);
    });

    win->show();
    return win;
}

WaveEditorWindow* MainWindow::openWaveEditor(const QString& track_id) {
    std::string sid = track_id.toStdString();
    Track* trk = project_.findTrack(sid);
    if (!trk || trk->kind != TrackKind::Audio) return nullptr;

    auto eit = wave_editors_.find(sid);
    if (eit != wave_editors_.end() && eit->second) {
        eit->second->show();
        eit->second->raise();
        eit->second->activateWindow();
        return eit->second;
    }

    WaveEditSession* session = nullptr;
    auto sit = wave_sessions_.find(sid);
    if (sit != wave_sessions_.end() && sit->second) {
        session = sit->second;
    } else {
        AudioBuffer buf;
        if (!engine_.getAudioBuffer(sid, buf)) {
            buf.allocate(trk->channels > 0 ? trk->channels : 2, 0, project_.sample_rate,
                         trk->channel_layout, trk->channel_mask);
        }
        std::string resolved_audio = project_.resolveAssetPath(trk->audio_file);
        session = new WaveEditSession(sid, trk->name, buf, resolved_audio, this);
        wave_sessions_[sid] = session;

        // Live sync from Wave Editor -> MixerEngine & Timeline!
        connect(session, &WaveEditSession::bufferChanged, this, [this, sid, session]() {
            engine_.updateAudioBuffer(sid, session->buffer());
            timeline_->rebuildCache();
        });
    }

    auto* win = new WaveEditorWindow(session, this);
    wave_editors_[sid] = win;
    connect(win, &WaveEditorWindow::audioSaved, this, [this](const QString& tid, const QString& path) {
        if (Track* t = project_.findTrack(tid.toStdString())) {
            if (t->audio_file.empty()) t->audio_file = path.toStdString();
        }
        statusBar()->showMessage("Audio asset saved: " + path, 3500);
    });
    connect(win, &QObject::destroyed, this, [this, sid]() {
        wave_editors_.erase(sid);
    });

    win->show();
    return win;
}

int MainWindow::registerVst3Plugins(const std::vector<Vst3PluginInfo>& found) {
    int added = 0;
    for (const auto& pi : found) {
        bool exists = false;
        for (const auto& slot : project_.instruments) {
            if (slot.type == InstrumentType::Vst3 &&
                slot.class_id == pi.class_id &&
                slot.plugin_path == pi.bundle_path) {
                exists = true;
                break;
            }
        }
        if (exists) continue;
        InstrumentSlot slot;
        slot.id = "inst_vst3_" + std::to_string(project_.instruments.size() + 1);
        slot.name = pi.name.empty() ? "VST3 Synth" : pi.name;
        slot.type = InstrumentType::Vst3;
        slot.plugin_path = pi.bundle_path;
        slot.class_id = pi.class_id;
        slot.state_file = "assets/states/" + slot.id + ".vststate";
        project_.instruments.push_back(std::move(slot));
        ++added;
    }
    if (added > 0) {
        reloadEngineAndUi();
    }
    return added;
}

void MainWindow::onLoadVst3Plugin() {
    QString path = QFileDialog::getExistingDirectory(this, "Select VST3 Bundle (.vst3 directory)");
    if (path.isEmpty()) {
        path = QFileDialog::getOpenFileName(this, "Select VST3 Binary (.vst3 / .so)", "", "VST3 (*.vst3 *.so)");
    }
    if (path.isEmpty()) return;

    std::vector<Vst3PluginInfo> found;
    Result r = Vst3Scanner::scanBundle(path.toStdString(), found);
    if (!r || found.empty()) {
        QMessageBox::critical(this, "Load VST3 Failed",
                              QString::fromStdString(r.ok ? "No Audio Module Class found in bundle." : r.error));
        return;
    }
    int added = registerVst3Plugins(found);
    statusBar()->showMessage(QString("Registered %1 VST3 plugin(s) from %2").arg(added).arg(path), 4000);
}

void MainWindow::onScanVst3Directory() {
    QString dir = QFileDialog::getExistingDirectory(this, "Select Folder to Scan for VST3 Plugins");
    if (dir.isEmpty()) return;
    auto found = Vst3Scanner::scanDirectory(dir.toStdString(), true);
    int added = registerVst3Plugins(found);
    QMessageBox::information(this, "VST3 Scan Complete",
                             QString("Found %1 instrument(s), added %2 new slot(s).").arg(found.size()).arg(added));
}

void MainWindow::onScanVst3DefaultPaths() {
    auto found = Vst3Scanner::scanDefaultPaths(true);
    int added = registerVst3Plugins(found);
    QMessageBox::information(this, "System VST3 Scan Complete",
                             QString("Found %1 instrument(s), added %2 new slot(s).").arg(found.size()).arg(added));
}

void MainWindow::onSaveAllVst3States() {
    Result r = engine_.saveAllVst3States();
    if (!r) {
        QMessageBox::critical(this, "Save VST3 States Failed", QString::fromStdString(r.error));
    } else {
        statusBar()->showMessage("Saved all VST3 states (.vststate).", 3000);
    }
}

void MainWindow::setVirtualKeyboardVisible(bool visible) {
    if (virtual_keyboard_) virtual_keyboard_->setVisible(visible);
    if (toggle_kbd_act_ && toggle_kbd_act_->isChecked() != visible) {
        toggle_kbd_act_->setChecked(visible);
    }
}

void MainWindow::refreshMidiInputPorts() {
    if (!virtual_keyboard_) return;
    auto ports = MidiInputManager::listPorts();
    virtual_keyboard_->setMidiPorts(ports, midi_in_.activePortName());
}

Vst3EditorWindow* MainWindow::openVst3NativeEditor(const QString& track_id) {
    Track* trk = project_.findTrack(track_id.toStdString());
    if (!trk || trk->kind != TrackKind::Midi) return nullptr;
    const InstrumentSlot* slot = project_.findInstrument(trk->instrument_id);
    if (!slot || !engine_.isInstrumentVst3(slot->id)) return nullptr;

    auto eit = vst3_editors_.find(slot->id);
    if (eit != vst3_editors_.end() && eit->second) {
        eit->second->show();
        eit->second->raise();
        eit->second->activateWindow();
        return eit->second;
    }

    vst3::IPlugView* view = engine_.createInstrumentPlugView(slot->id);
    if (!view) return nullptr;

    std::string resolved_state = slot->state_file.empty() ? "" : project_.resolveAssetPath(slot->state_file);
    auto* win = new Vst3EditorWindow(&engine_, *slot, resolved_state, this);
    bool attached = win->attachView(view);
    view->release();
    if (!attached) {
        delete win;
        return nullptr;
    }

    std::string iid = slot->id;
    vst3_editors_[iid] = win;
    win->setAttribute(Qt::WA_DeleteOnClose);
    connect(win, &Vst3EditorWindow::openGenericParamsRequested, this,
            &MainWindow::openInstrumentDialogByInstId);
    connect(win, &Vst3EditorWindow::stateSaved, this, [this](const QString&, const QString& path) {
        statusBar()->showMessage("Saved VST3 state: " + path, 3500);
    });
    connect(win, &QObject::destroyed, this, [this, iid]() {
        vst3_editors_.erase(iid);
    });
    win->show();
    return win;
}

Vst3ParamDialog* MainWindow::openInstrumentDialogByInstId(const QString& inst_id) {
    const InstrumentSlot* slot = project_.findInstrument(inst_id.toStdString());
    if (!slot) return nullptr;

    std::string resolved_state = slot->state_file.empty() ? "" : project_.resolveAssetPath(slot->state_file);
    auto* dlg = new Vst3ParamDialog(&engine_, *slot, resolved_state, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    connect(dlg, &Vst3ParamDialog::stateSaved, this, [this](const QString&, const QString& path) {
        statusBar()->showMessage("Saved VST3 state: " + path, 3500);
    });
    dlg->show();
    return dlg;
}

Vst3ParamDialog* MainWindow::openInstrumentDialog(const QString& track_id) {
    Track* trk = project_.findTrack(track_id.toStdString());
    if (!trk || trk->kind != TrackKind::Midi) return nullptr;
    return openInstrumentDialogByInstId(QString::fromStdString(trk->instrument_id));
}

QWidget* MainWindow::openInstrumentEditor(const QString& track_id) {
    // 1. Prefer native VST3 IPlugView GUI when available
    if (Vst3EditorWindow* native_win = openVst3NativeEditor(track_id)) {
        return native_win;
    }
    // 2. Graceful fallback to generic parameter & .vststate dialog
    return openInstrumentDialog(track_id);
}

void MainWindow::reloadEngineAndUi() {
    closeAllEditors();
    bool was_running = audio_out_.isRunning();
    engine_.stop();
    if (was_running) audio_out_.stop();

    Result r = engine_.loadProject(project_, 512);
    if (!r) {
        QMessageBox::warning(this, "Engine Warning", QString::fromStdString(r.error));
    } else {
        auto warns = engine_.loadWarnings();
        if (!warns.empty()) {
            statusBar()->showMessage(QString::fromStdString("Warning: " + warns.front()), 6000);
        }
    }

    master_layout_combo_->blockSignals(true);
    for (int i = 0; i < master_layout_combo_->count(); ++i) {
        if (static_cast<ChannelLayout>(master_layout_combo_->itemData(i).toInt()) == project_.master_bus.layout) {
            master_layout_combo_->setCurrentIndex(i);
            break;
        }
    }
    master_layout_combo_->blockSignals(false);

    master_vol_slider_->blockSignals(true);
    master_vol_slider_->setValue(static_cast<int>(std::round(project_.master_bus.volume_db * 10.0f)));
    master_vol_label_->setText(QString::number(project_.master_bus.volume_db, 'f', 1) + " dB");
    master_vol_slider_->blockSignals(false);

    auto names = channelNames(project_.master_bus.layout, project_.master_bus.channels);
    master_meter_->setChannels(static_cast<int>(project_.master_bus.channels), names);

    rebuildTrackListUi();
    if (virtual_keyboard_) {
        virtual_keyboard_->setMidiTracks(project_.tracks, engine_.liveMonitorTrack());
    }
    timeline_->setEngine(&engine_);
    updateWindowTitle();
}

void MainWindow::rebuildTrackListUi() {
    for (auto* row : track_rows_) {
        track_list_layout_->removeWidget(row);
        row->deleteLater();
    }
    track_rows_.clear();

    for (const auto& trk : project_.tracks) {
        auto* row = new TrackRowWidget(trk, project_.instruments, track_list_container_);
        track_list_layout_->insertWidget(track_list_layout_->count() - 1, row);
        track_rows_.push_back(row);

        connect(row, &TrackRowWidget::volumeChanged, this, [this](const QString& id, float db) {
            if (Track* t = project_.findTrack(id.toStdString())) t->volume_db = db;
            engine_.setTrackVolumeDb(id.toStdString(), db);
        });
        connect(row, &TrackRowWidget::panChanged, this, [this](const QString& id, float px, float py) {
            if (Track* t = project_.findTrack(id.toStdString())) { t->pan_x = px; t->pan_y = py; }
            engine_.setTrackPan(id.toStdString(), px, py);
        });
        connect(row, &TrackRowWidget::muteToggled, this, [this](const QString& id, bool m) {
            if (Track* t = project_.findTrack(id.toStdString())) t->mute = m;
            engine_.setTrackMute(id.toStdString(), m);
        });
        connect(row, &TrackRowWidget::soloToggled, this, [this](const QString& id, bool s) {
            if (Track* t = project_.findTrack(id.toStdString())) t->solo = s;
            engine_.setTrackSolo(id.toStdString(), s);
        });
        connect(row, &TrackRowWidget::midiChannelChanged, this, [this](const QString& id, int ch) {
            if (Track* t = project_.findTrack(id.toStdString())) {
                t->midi_channel = static_cast<uint8_t>(ch);
                reloadEngineAndUi();
            }
        });
        connect(row, &TrackRowWidget::instrumentChanged, this, [this](const QString& id, const QString& inst_id) {
            if (Track* t = project_.findTrack(id.toStdString())) {
                t->instrument_id = inst_id.toStdString();
                reloadEngineAndUi();
            }
        });
        connect(row, &TrackRowWidget::openEditorRequested, this, [this](const QString& id, const QString& kind) {
            if (kind == "midi") {
                openMidiEditor(id);
            } else {
                openWaveEditor(id);
            }
        });
        connect(row, &TrackRowWidget::openInstrumentRequested, this, [this](const QString& id) {
            openInstrumentEditor(id);
        });
        connect(row, &TrackRowWidget::removeTrackRequested, this, [this](const QString& id) {
            std::string sid = id.toStdString();
            project_.tracks.erase(std::remove_if(project_.tracks.begin(), project_.tracks.end(),
                                                 [&](const Track& t) { return t.id == sid; }),
                                  project_.tracks.end());
            reloadEngineAndUi();
        });
    }
}

void MainWindow::startAudioDeviceIfNeeded() {
    if (audio_out_.isRunning()) return;
    AudioOutputConfig cfg;
    cfg.sample_rate = project_.sample_rate;
    cfg.device_channels = 2;
    cfg.period_frames = 512;
    cfg.backend = AudioBackendPreference::Auto;
    Result r = audio_out_.start(&engine_, cfg);
    if (r) {
        backend_label_->setText(QString::fromStdString(" Audio: " + audio_out_.activeBackendName() + " "));
    } else {
        backend_label_->setText(" Audio: Error ");
        QMessageBox::warning(this, "Audio Output", QString::fromStdString(r.error));
    }
}

void MainWindow::onPlay() {
    startAudioDeviceIfNeeded();
    engine_.play();
}

void MainWindow::onPause() {
    engine_.pause();
}

void MainWindow::onStop() {
    engine_.stop();
    timeline_->setPlayheadSample(0);
    for (auto& kv : midi_editors_) {
        if (kv.second) kv.second->setPlayheadTick(0);
    }
    for (auto& kv : wave_editors_) {
        if (kv.second) kv.second->setPlayheadFrame(0);
    }
    master_meter_->reset();
    for (auto* row : track_rows_) row->meter()->reset();
}

void MainWindow::onLoopToggled(bool on) {
    int64_t end_smp = std::max<int64_t>(project_.sample_rate, engine_.totalLengthSamples());
    engine_.setLoop(on, 0, end_smp);
}

void MainWindow::onUiTick() {
    // Compensate for output buffering: the engine playhead counts samples handed
    // to the device, which become audible outputLatencyFrames later. Showing
    // the compensated position keeps cursor and actual sound in sync.
    const int64_t pos = engine_.playheadSample();
    const int64_t latency = static_cast<int64_t>(audio_out_.outputLatencyFrames());
    const int64_t disp_pos = std::max<int64_t>(0, pos - latency);
    timeline_->setPlayheadSample(disp_pos);

    // Follow the playhead: keep it in view while playing by scrolling the
    // timeline horizontally when it leaves the visible area.
    if (engine_.isPlaying() && timeline_scroll_ && timeline_ && project_.sample_rate > 0) {
        const double play_x = (static_cast<double>(disp_pos) / project_.sample_rate) *
                              timeline_->pixelsPerSecond();
        if (QScrollBar* hbar = timeline_scroll_->horizontalScrollBar()) {
            const int view_w = timeline_scroll_->viewport()->width();
            const int cur = hbar->value();
            if (view_w > 0 && (play_x < cur || play_x > cur + view_w)) {
                const int target = static_cast<int>(play_x - view_w * 0.15);
                hbar->setValue(std::clamp(target, hbar->minimum(), hbar->maximum()));
            }
        }
    }

    // Periodically refresh the backend label with the measured output latency.
    if ((++ui_tick_count_ % 30) == 0 && backend_label_ && audio_out_.isRunning()) {
        const double lat_ms = (project_.sample_rate > 0)
            ? (static_cast<double>(latency) * 1000.0 / project_.sample_rate) : 0.0;
        backend_label_->setText(QString::fromStdString(
            " Audio: " + audio_out_.activeBackendName() +
            (latency > 0 ? " (" + std::to_string(static_cast<int64_t>(lat_ms + 0.5)) + " ms)" : "") + " "));
    }

    const int64_t pos_for_time = disp_pos;
    double sec = (project_.sample_rate > 0) ? static_cast<double>(pos_for_time) / project_.sample_rate : 0.0;
    int64_t cur_tick = engine_.effectiveConductor().secondsToTick(sec);
    for (auto& kv : midi_editors_) {
        if (kv.second) kv.second->setPlayheadTick(cur_tick);
    }
    for (auto& kv : wave_editors_) {
        if (kv.second) {
            int64_t offset = 0;
            if (const Track* t = project_.findTrack(kv.first)) offset = t->start_sample;
            kv.second->setPlayheadFrame(disp_pos - offset);
        }
    }

    int mins = static_cast<int>(sec) / 60;
    double rem = sec - mins * 60.0;
    time_label_->setText(QString("%1:%2  |  %3 smp")
                             .arg(mins, 2, 10, QChar('0'))
                             .arg(rem, 6, 'f', 3, QChar('0'))
                             .arg(disp_pos));

    for (size_t i = 0; i < track_rows_.size(); ++i) {
        float pk = engine_.getTrackPeak(i);
        track_rows_[i]->meter()->decayAll(0.84f);
        if (pk > 0.0f) track_rows_[i]->meter()->setPeakLinear(0, pk);
    }
    master_meter_->decayAll(0.84f);
    for (uint32_t c = 0; c < project_.master_bus.channels && c < 8; ++c) {
        float pk = engine_.getMasterPeak(c);
        if (pk > 0.0f) master_meter_->setPeakLinear(static_cast<int>(c), pk);
    }
    engine_.resetPeaks();
}

void MainWindow::updateWindowTitle() {
    QString t = QString::fromUtf8(kAppDisplayName) + " — " + QString::fromStdString(project_.name);
    if (!current_project_path_.empty()) {
        t += " [" + QFileInfo(QString::fromStdString(current_project_path_)).fileName() + "]";
    }
    setWindowTitle(t);
}

} // namespace ethdaw
