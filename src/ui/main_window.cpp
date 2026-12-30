#include "ui/main_window.hpp"
#include "ui/export_dialog.hpp"
#include "ui/fx_chain_dialog.hpp"

#include "core/app_info.hpp"
#include "core/utf8_path.hpp"
#include "core/audio_io.hpp"
#include "core/smf_io.hpp"
#include "engine/builtin_synth.hpp"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QPainter>
#include <QProcess>
#include <QProgressBar>
#include <QProgressDialog>
#include <QThread>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include "ui/spectrogram_util.hpp"
#include <QElapsedTimer>
#include <QScrollBar>
#include <QSettings>
#include <QStringList>
#include <QSplitter>
#include <QStatusBar>
#include <QPointer>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>
#include <algorithm>
#include <set>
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
    ui_timer_->setInterval(50); // 20 Hz playhead & peak meter refresh (enough for meters; halves XWayland repaint load)
    connect(ui_timer_, &QTimer::timeout, this, &MainWindow::onUiTick);
    ui_timer_->start();

    // Deferred startup scan: register installed VST3 instruments (incl.
    // SurfGM) as slots so they show up in track instrument selectors
    // without requiring a manual scan from the menu.
    statusBar()->showMessage(
        QStringLiteral("Ethdaw 起動完了 — プロジェクトを開くかSMFを読み込んでください"), 0);
    QTimer::singleShot(1500, this, [this]() {
        std::vector<std::string> scan_errors;
        auto found = Vst3Scanner::scanDefaultPaths(true, &scan_errors);
        if (!scan_errors.empty()) {
            statusBar()->showMessage(
                QString("VST3 scan: %1 failed (first: %2)")
                    .arg(static_cast<int>(scan_errors.size()))
                    .arg(QString::fromStdString(scan_errors.front())), 12000);
        }
        if (!found.empty()) registerVst3Plugins(found);
    });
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
            // Delete synchronously (not deleteLater): callers reload the
            // engine right after this, which frees the plugin instances.
            // A lingering editor widget whose view/component pointers are
            // already freed crashes on its next event (resize/paint/timer)
            // when the user opens a panel again.
            delete kv.second;
        }
    }
    vst3_editors_.clear();
}

void MainWindow::addToRecentFiles(const QString& path) {
    const QString abs_path = QFileInfo(path).absoluteFilePath();
    if (abs_path.isEmpty() || !QFileInfo::exists(abs_path)) return;
    QSettings settings(QStringLiteral("antarcticlion"), QStringLiteral("ethdaw"));
    QStringList list = settings.value(QStringLiteral("recentFiles")).toStringList();
    for (auto it = list.begin(); it != list.end();) {
        if ((*it).compare(abs_path, Qt::CaseInsensitive) == 0) it = list.erase(it);
        else ++it;
    }
    list.prepend(abs_path);
    while (list.size() > 3) list.removeLast();
    settings.setValue(QStringLiteral("recentFiles"), list);
    settings.sync();
}

void MainWindow::rebuildRecentFileMenu() {
    if (!file_menu_) return;
    for (QAction* act : recent_menu_actions_) {
        file_menu_->removeAction(act);
        delete act;
    }
    recent_menu_actions_.clear();

    QSettings settings(QStringLiteral("antarcticlion"), QStringLiteral("ethdaw"));
    const QStringList stored = settings.value(QStringLiteral("recentFiles")).toStringList();
    QStringList existing;
    for (const QString& p : stored) {
        if (QFileInfo::exists(p)) existing << p;
    }
    if (existing.size() != stored.size()) {
        settings.setValue(QStringLiteral("recentFiles"), existing);
        settings.sync();
    }
    if (existing.isEmpty()) return;

    recent_menu_actions_ << file_menu_->addSeparator();
    for (int i = 0; i < existing.size(); ++i) {
        const QFileInfo fi(existing[i]);
        QAction* act = file_menu_->addAction(
            QString("&%1 %2").arg(i + 1).arg(fi.fileName()));
        act->setToolTip(fi.absoluteFilePath());
        act->setData(fi.absoluteFilePath());
        const QString p = fi.absoluteFilePath();
        connect(act, &QAction::triggered, this, [this, p]() { openRecentFile(p); });
        recent_menu_actions_ << act;
    }
}

void MainWindow::openRecentFile(const QString& path) {
    const QString suf = QFileInfo(path).suffix().toLower();
    if (suf == QStringLiteral("mid") || suf == QStringLiteral("midi")) {
        importSmfIntoProject(path, /*append=*/false);
    } else {
        openProjectFile(path);
    }
}

void MainWindow::setupMenus() {
    auto* file_menu = menuBar()->addMenu("&File");
    file_menu_ = file_menu;
    file_menu->addAction("&New Project", this, &MainWindow::onNewProject, QKeySequence::New);
    file_menu->addAction("&Open .ethdaw...", this, &MainWindow::onOpenProject, QKeySequence::Open);
    file_menu->addAction("Open &SMF as Project...", this, &MainWindow::onOpenSmfAsProject);
    file_menu->addAction("&Import SMF Tracks...", this, &MainWindow::onImportSmfTracks);
    file_menu->addAction("&Save", this, &MainWindow::onSaveProject, QKeySequence::Save);
    file_menu->addAction("Save &As...", this, &MainWindow::onSaveProjectAs, QKeySequence::SaveAs);
    file_menu->addSeparator();
    file_menu->addAction("Create 5.1 &Demo Project...", this, &MainWindow::onCreateDemoDialog);
    file_menu->addAction("&Export WAV / FLAC...", this, &MainWindow::onExportAudio, QKeySequence("Ctrl+E"));
    file_menu->addAction("Export Spectrogram &Video (MKV)...", this, &MainWindow::onExportSpectrogramVideo);
    file_menu->addSeparator();
    file_menu->addAction("&Quit", this, &QWidget::close, QKeySequence::Quit);
    connect(file_menu, &QMenu::aboutToShow, this, &MainWindow::rebuildRecentFileMenu);
    rebuildRecentFileMenu();

    auto* trk_menu = menuBar()->addMenu("&Track");
    trk_menu->addAction("Add &MIDI Track (1CH + Instrument)...", this, &MainWindow::onAddMidiTrack);
    trk_menu->addAction("Add &Audio Track (WAV / FLAC)...", this, &MainWindow::onAddAudioTrack);
    trk_menu->addSeparator();
    trk_menu->addAction("Render MIDI Tracks to Audio (&Freeze)...", this, &MainWindow::onFreezeMidiTracks);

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
    auto* spectro_act = view_menu->addAction(
        QStringLiteral("Spectrogram表示（トラックビュー）"), this, [this](bool checked) {
            timeline_->setSpectrogramMode(checked);
        });
    spectro_act->setCheckable(true);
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

    seek_start_btn_ = new QPushButton("先頭", this);
    seek_start_btn_->setToolTip("曲の先頭へ移動");
    seek_prev_bar_btn_ = new QPushButton("前の小節", this);
    seek_prev_bar_btn_->setToolTip("前の小節の先頭へ移動");
    play_btn_ = new QPushButton("Play", this);
    pause_btn_ = new QPushButton("Pause", this);
    stop_btn_ = new QPushButton("Stop", this);
    seek_next_bar_btn_ = new QPushButton("次の小節", this);
    seek_next_bar_btn_->setToolTip("次の小節の先頭へ移動");
    seek_end_btn_ = new QPushButton("曲の最後", this);
    seek_end_btn_->setToolTip("曲の最後へ移動");
    loop_btn_ = new QPushButton("Loop", this);
    loop_btn_->setCheckable(true);

    tb->addWidget(seek_start_btn_);
    tb->addWidget(seek_prev_bar_btn_);
    tb->addWidget(play_btn_);
    tb->addWidget(pause_btn_);
    tb->addWidget(stop_btn_);
    tb->addWidget(seek_next_bar_btn_);
    tb->addWidget(seek_end_btn_);
    tb->addWidget(loop_btn_);
    tb->addSeparator();

    // Cursor position readout (bar.beat.tick), next to the transport buttons
    pos_label_ = new QLabel("1.1.000", this);
    pos_label_->setStyleSheet(
        "font-family: monospace; font-size: 13px; color: #FFD479; "
        "background: #1A1E24; border: 1px solid #333A45; border-radius: 3px; padding: 2px 8px;");
    pos_label_->setMinimumWidth(86);
    pos_label_->setToolTip("カーソル位置（小節.拍.ティック）");
    tb->addWidget(pos_label_);

    view_cursor_btn_ = new QPushButton("ビューをカーソルへ", this);
    view_cursor_btn_->setToolTip("タイムラインビューをカーソル（再生位置）へ移動");
    tb->addWidget(view_cursor_btn_);

    // Second toolbar row: keeps the top button rows from clipping at the
    // right edge when the window is narrow.
    auto* tb2 = addToolBar("Transport2");
    tb2->setMovable(false);
    tb2->setStyleSheet(
        "QToolBar { background: #202328; border-bottom: 1px solid #3A3F4B; spacing: 6px; padding: 4px 8px; }"
        "QPushButton { background: #343A44; color: #E8ECF2; border: 1px solid #4A5260; border-radius: 3px; padding: 3px 8px; font-weight: bold; }"
        "QPushButton:hover { background: #434B58; }"
        "QPushButton:checked { background: #2E86DE; color: white; }"
    );

    time_label_ = new QLabel("00:00.000  |  0 smp", this);
    time_label_->setStyleSheet("font-family: monospace; font-size: 13px; color: #67E6DC; padding: 0 8px;");
    time_label_->setMinimumWidth(155);
    tb2->addWidget(time_label_);
    tb2->addSeparator();

    tb2->addWidget(new QLabel(" Master Bus: ", this));
    master_layout_combo_ = new QComboBox(this);
    master_layout_combo_->addItem("Mono (1ch)",   static_cast<int>(ChannelLayout::Mono));
    master_layout_combo_->addItem("Stereo (2ch)", static_cast<int>(ChannelLayout::Stereo));
    master_layout_combo_->addItem("5.0 (5ch)",    static_cast<int>(ChannelLayout::Surround50));
    master_layout_combo_->addItem("5.1 (6ch)",    static_cast<int>(ChannelLayout::Surround51));
    master_layout_combo_->addItem("7.0 (7ch)",    static_cast<int>(ChannelLayout::Surround70));
    master_layout_combo_->addItem("7.1 (8ch)",    static_cast<int>(ChannelLayout::Surround71));
    master_layout_combo_->setCurrentIndex(1);
    tb2->addWidget(master_layout_combo_);

    auto* master_fx_btn = new QPushButton("Master FX", this);
    master_fx_btn->setToolTip("マスターバスFXチェーン編集");
    tb2->addWidget(master_fx_btn);
    connect(master_fx_btn, &QPushButton::clicked, this, [this]() {
        openFxChainDialog("");
    });

    auto* add_midi_btn = new QPushButton("+ MIDI", this);
    auto* add_wav_btn = new QPushButton("+ Audio", this);
    auto* export_btn = new QPushButton("Export", this);
    auto* freeze_sel_btn = new QPushButton(QStringLiteral("選択トラックをフリーズ"), this);
    freeze_sel_btn->setToolTip(QStringLiteral("Sボタンで選択したトラックをまとめてフリーズ"));
    tb2->addSeparator();
    tb2->addWidget(add_midi_btn);
    tb2->addWidget(add_wav_btn);
    tb2->addWidget(export_btn);
    tb2->addWidget(freeze_sel_btn);

    backend_label_ = new QLabel(" Audio: Idle ", this);
    backend_label_->setStyleSheet("color: #9AA4B2; font-size: 11px;");
    statusBar()->addPermanentWidget(backend_label_);

    load_progress_ = new QProgressBar(this);
    load_progress_->setRange(0, 100);
    load_progress_->setFixedWidth(170);
    load_progress_->setVisible(false);
    statusBar()->addPermanentWidget(load_progress_);

    connect(seek_start_btn_, &QPushButton::clicked, this, &MainWindow::onSeekStart);
    connect(seek_prev_bar_btn_, &QPushButton::clicked, this, &MainWindow::onSeekPrevBar);
    connect(seek_next_bar_btn_, &QPushButton::clicked, this, &MainWindow::onSeekNextBar);
    connect(seek_end_btn_, &QPushButton::clicked, this, &MainWindow::onSeekEnd);
    connect(view_cursor_btn_, &QPushButton::clicked, this, &MainWindow::onViewToCursor);
    connect(play_btn_, &QPushButton::clicked, this, &MainWindow::onPlay);
    connect(pause_btn_, &QPushButton::clicked, this, &MainWindow::onPause);
    connect(stop_btn_, &QPushButton::clicked, this, &MainWindow::onStop);
    connect(loop_btn_, &QPushButton::toggled, this, &MainWindow::onLoopToggled);
    connect(master_layout_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onMasterLayoutChanged);
    connect(add_midi_btn, &QPushButton::clicked, this, &MainWindow::onAddMidiTrack);
    connect(add_wav_btn, &QPushButton::clicked, this, &MainWindow::onAddAudioTrack);
    connect(export_btn, &QPushButton::clicked, this, &MainWindow::onExportAudio);
    connect(freeze_sel_btn, &QPushButton::clicked, this, &MainWindow::onFreezeSelectedTracks);
}

void MainWindow::setupCentralWorkspace() {
    auto* outer_root = new QWidget(this);
    auto* outer_vlay = new QVBoxLayout(outer_root);
    // 16px side margins so track-drag handles stay clear of the window frame
    outer_vlay->setContentsMargins(16, 0, 16, 0);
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

    auto* track_hdr = new QWidget(left_panel);
    track_hdr->setFixedHeight(TimelineWidget::kRulerHeight);
    track_hdr->setStyleSheet("background: #242830; border-bottom: 1px solid #464C58;");
    auto* track_hdr_lay = new QHBoxLayout(track_hdr);
    track_hdr_lay->setContentsMargins(6, 0, 6, 0);
    track_hdr_lay->setSpacing(4);
    track_hdr_lay->addStretch(1);
    apply_inst_combo_ = new QComboBox(track_hdr);
    apply_inst_combo_->setFixedHeight(22);
    apply_inst_combo_->setMinimumWidth(90);
    apply_inst_combo_->setToolTip("全MIDIトラックの1番目の楽器にする楽器");
    track_hdr_lay->addWidget(apply_inst_combo_);
    auto* apply_all_btn = new QPushButton("全トラックへ適用", track_hdr);
    apply_all_btn->setFixedHeight(22);
    apply_all_btn->setToolTip("選択した楽器を全MIDIトラックの1番目の楽器に登録");
    track_hdr_lay->addWidget(apply_all_btn);
    connect(apply_all_btn, &QPushButton::clicked, this, [this]() {
        applyInstrumentToAllMidiTracks();
    });
    auto* mute_all_btn = new QPushButton(QStringLiteral("全ミュート"), left_panel);
    mute_all_btn->setFixedHeight(22);
    mute_all_btn->setCheckable(true);
    mute_all_btn->setToolTip(QStringLiteral("全トラックミュート（個別ミュートとは別枠。右クリックで個別ミュートも全解除）"));
    mute_all_btn->setStyleSheet(
        QStringLiteral("QPushButton:checked { background: #D9534F; color: white; font-weight: bold; }"));
    track_hdr_lay->addWidget(mute_all_btn);
    connect(mute_all_btn, &QPushButton::toggled, this, [this](bool on) {
        engine_.setMuteAll(on);
    });
    mute_all_btn->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(mute_all_btn, &QPushButton::customContextMenuRequested, this,
            [this, mute_all_btn](const QPoint& pos) {
        QMenu menu(mute_all_btn);
        QAction* clear_ind = menu.addAction(QStringLiteral("個別ミュートも全て解除"));
        QAction* chosen = menu.exec(mute_all_btn->mapToGlobal(pos));
        if (chosen == clear_ind) {
            for (auto& t : project_.tracks) t.mute = false;
            reloadEngineAndUi();
            statusBar()->showMessage(QStringLiteral("個別ミュートを全て解除しました"), 3000);
        }
    });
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
    connect(timeline_scroll_->verticalScrollBar(), &QScrollBar::valueChanged,
            this, [this](int v) { timeline_->setVerticalScrollOffset(v); });
    connect(timeline_, &TimelineWidget::seekRequested, this, [this](int64_t sample) {
        engine_.seekSample(sample);
    });
    connect(timeline_, &TimelineWidget::laneContextMenuRequested, this,
            &MainWindow::showLaneContextMenu);
    connect(timeline_, &TimelineWidget::clipFadeChanged, this,
            [this](const QString& track_id, int clip_idx, int64_t fade_in_samples,
                   int64_t fade_out_samples) {
                Track* t = project_.findTrack(track_id.toStdString());
                if (!t || clip_idx < 0 || clip_idx >= static_cast<int>(t->clips.size())) return;
                AudioClip& c = t->clips[static_cast<size_t>(clip_idx)];
                c.fade_in_samples = std::max<int64_t>(0, fade_in_samples);
                c.fade_out_samples = std::max<int64_t>(0, fade_out_samples);
                reloadEngineAndUi();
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

    // Plugin panel visibility row (between toolbar and track view):
    // one toggle button per loaded VST3 instrument, filled by rebuildPluginBar().
    plugin_bar_ = new QWidget(outer_root);
    plugin_bar_->setFixedHeight(30);
    plugin_bar_->setStyleSheet("background: #1A1E24; border-bottom: 1px solid #333A45;");
    plugin_bar_layout_ = new QHBoxLayout(plugin_bar_);
    plugin_bar_layout_->setContentsMargins(6, 2, 6, 2);
    plugin_bar_layout_->setSpacing(6);
    auto* panel_lbl = new QLabel("Panel:", plugin_bar_);
    panel_lbl->setStyleSheet("color: #8B95A5; font-size: 11px;");
    plugin_bar_layout_->addWidget(panel_lbl);
    plugin_bar_layout_->addStretch(1);
    // Fixed horizontal zoom controls (right end of the plugin bar row)
    zoom_out_btn_ = new QPushButton(QStringLiteral("縮小"), plugin_bar_);
    zoom_out_btn_->setToolTip(QStringLiteral("トラックビューの横スケールを縮小（1/2）"));
    zoom_default_btn_ = new QPushButton(QStringLiteral("規定"), plugin_bar_);
    zoom_default_btn_->setToolTip(QStringLiteral("トラックビューの横スケールを規定サイズに戻す"));
    zoom_in_btn_ = new QPushButton(QStringLiteral("拡大"), plugin_bar_);
    zoom_in_btn_->setToolTip(QStringLiteral("トラックビューの横スケールを拡大（2倍）"));
    connect(zoom_out_btn_, &QPushButton::clicked, this,
            [this]() { applyTimelineZoom(timeline_zoom_idx_ - 1); });
    connect(zoom_default_btn_, &QPushButton::clicked, this,
            [this]() { applyTimelineZoom(2); });
    connect(zoom_in_btn_, &QPushButton::clicked, this,
            [this]() { applyTimelineZoom(timeline_zoom_idx_ + 1); });
    plugin_bar_layout_->addWidget(zoom_out_btn_);
    plugin_bar_layout_->addWidget(zoom_default_btn_);
    plugin_bar_layout_->addWidget(zoom_in_btn_);
    outer_vlay->addWidget(plugin_bar_);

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

void MainWindow::setLoadProgress(int percent, const QString& text) {
    if (load_progress_) {
        load_progress_->setVisible(true);
        load_progress_->setValue(percent);
    }
    statusBar()->showMessage(text);
    QCoreApplication::processEvents();
}

void MainWindow::clearLoadProgress() {
    if (load_progress_) {
        load_progress_->setVisible(false);
        load_progress_->setValue(0);
    }
}

bool MainWindow::openProjectFile(const QString& ethdaw_path) {
    engine_.stop();
    setLoadProgress(10, QStringLiteral("プロジェクトを読み込み中..."));
    Project loaded;
    Result r = Project::loadFile(ethdaw_path.toStdString(), loaded);
    if (!r) {
        clearLoadProgress();
        QMessageBox::critical(this, "Open Project Failed", QString::fromStdString(r.error));
        return false;
    }
    project_ = std::move(loaded);
    current_project_path_ = ethdaw_path.toStdString();
    setLoadProgress(45, QStringLiteral("エンジンに読み込み中..."));
    reloadEngineAndUi();
    setLoadProgress(95, QStringLiteral("仕上げ中..."));
    clearLoadProgress();
    // The startup scan registers plugins into whatever project is open at
    // that moment; re-scan so installed instruments (e.g. KinokoLive) that
    // are not saved in this project still appear in track selectors.
    QTimer::singleShot(300, this, [this]() {
        std::vector<std::string> scan_errors;
        auto found = Vst3Scanner::scanDefaultPaths(true, &scan_errors);
        if (!scan_errors.empty()) {
            statusBar()->showMessage(
                QString("VST3 scan: %1 failed (first: %2)")
                    .arg(static_cast<int>(scan_errors.size()))
                    .arg(QString::fromStdString(scan_errors.front())), 12000);
        }
        if (!found.empty()) registerVst3Plugins(found);
    });
    addToRecentFiles(ethdaw_path);
    statusBar()->showMessage("Loaded: " + ethdaw_path, 4000);
    return true;
}

void MainWindow::duplicateTrack(const std::string& track_id) {
    int idx = -1;
    for (size_t i = 0; i < project_.tracks.size(); ++i) {
        if (project_.tracks[i].id == track_id) { idx = static_cast<int>(i); break; }
    }
    if (idx < 0) return;
    statusBar()->showMessage(QStringLiteral("トラックを複製しています..."), 0);
    Track copy = project_.tracks[static_cast<size_t>(idx)];
    std::string new_id = track_id + "_copy";
    for (int s = 2; project_.findTrack(new_id) != nullptr; ++s) {
        new_id = track_id + "_copy" + std::to_string(s);
    }
    copy.id = new_id;
    copy.name = copy.name + " copy";
    // MIDI: fork the SMF when an editor session exists so the copy (same CH,
    // usually re-assigned to another instrument) can be edited independently.
    if (copy.kind == TrackKind::Midi) {
        auto sit = midi_sessions_.find(track_id);
        if (sit != midi_sessions_.end() && sit->second) {
            const std::string dir = project_.base_dir.empty()
                ? std::string("assets/midi")
                : project_.base_dir + "/assets/midi";
            std::error_code ec;
            fs::create_directories(dir, ec);
            const std::string new_smf = dir + "/" + new_id + ".mid";
            auto* sess = new MidiEditSession(new_id, copy.name,
                                             sit->second->document(), new_smf, this);
            Result sr = sess->saveToSmf(new_smf);
            if (sr) {
                QString rel = QString::fromStdString(new_smf);
                if (!project_.base_dir.empty()) {
                    QDir base(QString::fromStdString(project_.base_dir));
                    rel = base.relativeFilePath(QFileInfo(rel).absoluteFilePath());
                }
                copy.midi_file = rel.toStdString();
                midi_sessions_[new_id] = sess;
                connect(sess, &MidiEditSession::documentChanged, this,
                        [this, new_id, sess]() {
                    engine_.updateMidiDocument(new_id, sess->document());
                    timeline_->rebuildCache();
                });
            } else {
                delete sess;
            }
        }
    }
    project_.tracks.insert(project_.tracks.begin() + idx + 1, std::move(copy));
    reloadEngineAndUi();
    statusBar()->showMessage(
        QStringLiteral("トラックを複製: ") +
            QString::fromStdString(project_.tracks[static_cast<size_t>(idx + 1)].name), 3000);
}

void MainWindow::splitClipAt(const std::string& track_id, int clip_idx,
                             int64_t timeline_sample) {
    Track* t = project_.findTrack(track_id);
    if (!t || clip_idx < 0 || clip_idx >= static_cast<int>(t->clips.size())) return;
    AudioClip& c = t->clips[static_cast<size_t>(clip_idx)];
    setLoadProgress(40, QStringLiteral("波形を読み込み中..."));
    AudioBuffer buf;
    if (!engine_.getAudioClipBuffer(track_id, static_cast<size_t>(clip_idx), buf) ||
        buf.empty()) {
        clearLoadProgress();
        statusBar()->showMessage(QStringLiteral("波形を読み込めませんでした"), 3000);
        return;
    }
    const int64_t src_len = static_cast<int64_t>(buf.numFrames());
    const int64_t len = c.lengthSamples(src_len);
    const int64_t rel = timeline_sample - c.start_sample;
    if (rel <= 0 || rel >= len) {
        clearLoadProgress();
        statusBar()->showMessage(QStringLiteral("クリップの端では分割できません"), 3000);
        return;
    }
    setLoadProgress(80, QStringLiteral("波形を分割中..."));
    const int64_t t0 = std::clamp<int64_t>(c.trim_start_sample, 0, src_len);
    const int64_t split_frame = t0 + rel;
    AudioClip second = c;
    second.start_sample = timeline_sample;
    second.trim_start_sample = split_frame;
    second.fade_in_samples = 0;
    c.trim_end_sample = split_frame;
    c.fade_out_samples = 0;
    t->clips.insert(t->clips.begin() + clip_idx + 1, second);
    reloadEngineAndUi();
    clearLoadProgress();
    statusBar()->showMessage(QStringLiteral("波形を指定位置で分割しました"), 3000);
}

void MainWindow::trimClipSilence(const std::string& track_id, int clip_idx) {
    Track* t = project_.findTrack(track_id);
    if (!t || clip_idx < 0 || clip_idx >= static_cast<int>(t->clips.size())) return;
    AudioClip& c = t->clips[static_cast<size_t>(clip_idx)];
    setLoadProgress(10, QStringLiteral("波形を読み込み中..."));
    AudioBuffer buf;
    if (!engine_.getAudioClipBuffer(track_id, static_cast<size_t>(clip_idx), buf) ||
        buf.empty()) {
        clearLoadProgress();
        statusBar()->showMessage(QStringLiteral("波形を読み込めませんでした"), 3000);
        return;
    }
    const int64_t src_len = static_cast<int64_t>(buf.numFrames());
    const int64_t t0 = std::clamp<int64_t>(c.trim_start_sample, 0, src_len);
    const int64_t t1 = (c.trim_end_sample >= 0)
                           ? std::min<int64_t>(c.trim_end_sample, src_len)
                           : src_len;
    // -60 dBFS peak threshold across all channels; scan in chunks so the
    // status-bar progress stays live on long files. Sound segments
    // separated by >= 1 bar of silence become separate clips.
    const uint32_t sr = engine_.sampleRate() > 0 ? engine_.sampleRate() : 48000;
    const TempoMap& conductor = project_.conductor;
    int64_t gap_thresh = 0;
    {
        const double clip_start_sec = static_cast<double>(c.start_sample) / sr;
        const int64_t start_tick = conductor.secondsToTick(clip_start_sec);
        int num = 4, den = 4;
        for (const auto& ts : conductor.time_signatures) {
            if (ts.tick <= start_tick) {
                num = std::max<int>(1, ts.numerator);
                den = std::max<int>(1, ts.denominator);
            }
        }
        const int64_t bar_ticks = static_cast<int64_t>(num) * conductor.ppqn * 4 / den;
        const double bar_sec = conductor.tickToSeconds(start_tick + bar_ticks) -
                               conductor.tickToSeconds(start_tick);
        gap_thresh = std::max<int64_t>(1, static_cast<int64_t>(std::llround(bar_sec * sr)));
    }
    constexpr float kThresh = 0.001f;
    std::vector<std::pair<int64_t, int64_t>> segs;
    int64_t seg_start = -1;
    int64_t silence_begin = -1;
    int64_t silence_run = 0;
    int64_t last_above = -1;
    const int64_t total_scan = std::max<int64_t>(1, t1 - t0);
    for (int64_t f = t0; f < t1;) {
        const int64_t chunk_end = std::min(t1, f + 262144);
        for (; f < chunk_end; ++f) {
            float pk = 0.0f;
            for (uint32_t ch = 0; ch < buf.numChannels(); ++ch) {
                pk = std::max(pk, std::fabs(buf.channels[ch][static_cast<size_t>(f)]));
            }
            if (pk >= kThresh) {
                if (seg_start < 0) {
                    seg_start = f;
                } else if (silence_run >= gap_thresh) {
                    segs.emplace_back(seg_start, silence_begin);
                    seg_start = f;
                }
                silence_run = 0;
                silence_begin = -1;
                last_above = f;
            } else if (seg_start >= 0) {
                if (silence_run == 0) silence_begin = f;
                ++silence_run;
            }
        }
        const int pct = 10 + static_cast<int>(80.0 * (f - t0) / total_scan);
        setLoadProgress(pct, QStringLiteral("無音部分をスキャン中... %1%").arg(pct));
    }
    setLoadProgress(95, QStringLiteral("無音部分をスキャン中..."));
    if (seg_start >= 0) segs.emplace_back(seg_start, last_above + 1);
    if (segs.empty()) {
        clearLoadProgress();
        statusBar()->showMessage(QStringLiteral("無音のみのためカットできません"), 3000);
        return;
    }
    if (segs.size() == 1 && segs[0].first == t0 && segs[0].second == t1) {
        clearLoadProgress();
        statusBar()->showMessage(QStringLiteral("無音部分はありませんでした"), 3000);
        return;
    }
    std::vector<AudioClip> new_clips;
    new_clips.reserve(segs.size());
    for (size_t i = 0; i < segs.size(); ++i) {
        AudioClip nc = c;
        nc.trim_start_sample = segs[i].first;
        nc.trim_end_sample = segs[i].second;
        nc.start_sample = c.start_sample + (segs[i].first - t0);
        const int64_t seg_len = segs[i].second - segs[i].first;
        if (i > 0) nc.fade_in_samples = 0;
        if (i + 1 < segs.size()) nc.fade_out_samples = 0;
        nc.fade_in_samples = std::min(nc.fade_in_samples, seg_len);
        nc.fade_out_samples = std::min(nc.fade_out_samples, seg_len);
        new_clips.push_back(nc);
    }
    t->clips.erase(t->clips.begin() + clip_idx);
    t->clips.insert(t->clips.begin() + clip_idx, new_clips.begin(), new_clips.end());
    reloadEngineAndUi();
    clearLoadProgress();
    if (segs.size() > 1) {
        statusBar()->showMessage(
            QStringLiteral("無音部分を自動カットし、%1箇所で分割しました")
                .arg(static_cast<int>(segs.size()) - 1),
            3000);
    } else {
        statusBar()->showMessage(QStringLiteral("無音部分を自動カットしました"), 3000);
    }
}

void MainWindow::duplicateClip(const std::string& track_id, int clip_idx) {
    Track* t = project_.findTrack(track_id);
    if (!t || clip_idx < 0 || clip_idx >= static_cast<int>(t->clips.size())) return;
    const AudioClip src = t->clips[static_cast<size_t>(clip_idx)];
    setLoadProgress(40, QStringLiteral("波形を読み込み中..."));
    int64_t len = 0;
    AudioBuffer buf;
    if (engine_.getAudioClipBuffer(track_id, static_cast<size_t>(clip_idx), buf) && !buf.empty()) {
        len = src.lengthSamples(static_cast<int64_t>(buf.numFrames()));
    }
    setLoadProgress(80, QStringLiteral("波形を複製中..."));
    AudioClip dup = src;
    dup.start_sample = src.start_sample + len;
    t->clips.push_back(dup);
    reloadEngineAndUi();
    clearLoadProgress();
    statusBar()->showMessage(QStringLiteral("波形を複製: ") +
                                 QFileInfo(QString::fromStdString(dup.file)).fileName(), 3000);
}

void MainWindow::deleteClip(const std::string& track_id, int clip_idx) {
    Track* t = project_.findTrack(track_id);
    if (!t || clip_idx < 0 || clip_idx >= static_cast<int>(t->clips.size())) return;
    t->clips.erase(t->clips.begin() + clip_idx);
    reloadEngineAndUi();
    statusBar()->showMessage(QStringLiteral("波形を削除しました"), 3000);
}

void MainWindow::pasteClipAt(int lane_idx, int64_t timeline_sample) {
    if (!has_clipboard_clip_) return;
    if (lane_idx < 0 || lane_idx >= static_cast<int>(project_.tracks.size())) return;
    Track* t = &project_.tracks[static_cast<size_t>(lane_idx)];
    if (t->kind != TrackKind::Audio) return;
    AudioClip c = clipboard_clip_;
    c.start_sample = std::max<int64_t>(0, timeline_sample);
    t->clips.push_back(c);
    reloadEngineAndUi();
    statusBar()->showMessage(QStringLiteral("波形を貼り付けました"), 3000);
}

void MainWindow::pasteClipAsNewTrack(int lane_idx, int64_t timeline_sample) {
    if (!has_clipboard_clip_) return;
    Track nt;
    nt.id = "trk_audio_" + std::to_string(project_.tracks.size() + 1);
    for (int s = 2; project_.findTrack(nt.id) != nullptr; ++s) {
        nt.id = "trk_audio_" + std::to_string(project_.tracks.size() + 1) + "_" +
                std::to_string(s);
    }
    nt.kind = TrackKind::Audio;
    nt.name = QFileInfo(QString::fromStdString(clipboard_clip_.file)).baseName().toStdString() +
              " (pasted)";
    nt.color_hex = "#2ECC71";
    AudioClip c = clipboard_clip_;
    c.start_sample = std::max<int64_t>(0, timeline_sample);
    nt.clips = {c};
    AudioBuffer probe;
    if (AudioIO::readFile(project_.resolveAssetPath(c.file), probe)) {
        nt.channels = static_cast<uint32_t>(probe.numChannels());
        nt.channel_layout = probe.layout;
        nt.channel_mask = probe.channel_mask;
    }
    const int at = std::clamp(lane_idx + 1, 0, static_cast<int>(project_.tracks.size()));
    project_.tracks.insert(project_.tracks.begin() + at, std::move(nt));
    reloadEngineAndUi();
    statusBar()->showMessage(QStringLiteral("波形を新しいトラックに貼り付けました"), 3000);
}

void MainWindow::showLaneContextMenu(int lane_idx, int clip_idx,
                                     const QPoint& global_pos, int64_t timeline_sample) {
    if (lane_idx < 0 || lane_idx >= static_cast<int>(project_.tracks.size())) return;
    const Track& trk = project_.tracks[static_cast<size_t>(lane_idx)];
    const std::string tid = trk.id;
    const bool is_audio = trk.kind == TrackKind::Audio;
    const bool clip_hit = is_audio && clip_idx >= 0 &&
                          clip_idx < static_cast<int>(trk.clips.size());

    QMenu menu(this);
    QAction* dup_trk = menu.addAction(QStringLiteral("トラックを複製"));
    QAction* copy_act = nullptr;
    QAction* dup_clip_act = nullptr;
    QAction* del_clip_act = nullptr;
    QAction* open_wave_act = nullptr;
    QAction* split_act = nullptr;
    QAction* trim_act = nullptr;
    if (clip_hit) {
        copy_act = menu.addAction(QStringLiteral("波形をコピー"));
        dup_clip_act = menu.addAction(QStringLiteral("波形を複製（直後に追加）"));
        split_act = menu.addAction(QStringLiteral("指定位置で分割"));
        trim_act = menu.addAction(QStringLiteral("無音部分を自動カット"));
        del_clip_act = menu.addAction(QStringLiteral("波形を削除"));
        open_wave_act = menu.addAction(QStringLiteral("波形エディタで開く"));
    }
    QAction* paste_act = nullptr;
    QAction* paste_new_act = nullptr;
    if (has_clipboard_clip_) {
        if (is_audio) {
            paste_act = menu.addAction(QStringLiteral("波形を貼り付け（この位置）"));
        }
        paste_new_act = menu.addAction(QStringLiteral("新しいオーディオトラックとして貼り付け"));
    }

    QAction* chosen = menu.exec(global_pos);
    if (!chosen) return;
    if (chosen == dup_trk) {
        duplicateTrack(tid);
    } else if (chosen == copy_act) {
        if (Track* t = project_.findTrack(tid)) {
            clipboard_clip_ = t->clips[static_cast<size_t>(clip_idx)];
            has_clipboard_clip_ = true;
            statusBar()->showMessage(QStringLiteral("波形をコピー: ") +
                                         QFileInfo(QString::fromStdString(clipboard_clip_.file)).fileName(),
                                     3000);
        }
    } else if (chosen == split_act) {
        splitClipAt(tid, clip_idx, timeline_sample);
    } else if (chosen == trim_act) {
        trimClipSilence(tid, clip_idx);
    } else if (chosen == dup_clip_act) {
        duplicateClip(tid, clip_idx);
    } else if (chosen == del_clip_act) {
        deleteClip(tid, clip_idx);
    } else if (chosen == open_wave_act) {
        openWaveEditor(QString::fromStdString(tid), clip_idx);
    } else if (chosen == paste_act) {
        pasteClipAt(lane_idx, timeline_sample);
    } else if (chosen == paste_new_act) {
        pasteClipAsNewTrack(lane_idx, timeline_sample);
    }
}

void MainWindow::onOpenProject() {
    QString path = QFileDialog::getOpenFileName(
        this, "Open Earth (ETHDAW_R1) Project", "",
        "Earth DAW Project (*.ethdaw *.qsdaw)");
    if (!path.isEmpty()) {
        openProjectFile(path);
    }
}

void MainWindow::onOpenSmfAsProject() {
    QString path = QFileDialog::getOpenFileName(
        this, "Open SMF as Project", "",
        "Standard MIDI File (*.mid *.midi *.MID *.MIDI)");
    if (!path.isEmpty()) {
        importSmfIntoProject(path, /*append=*/false);
    }
}

void MainWindow::onImportSmfTracks() {
    QString path = QFileDialog::getOpenFileName(
        this, "Import SMF Tracks", "",
        "Standard MIDI File (*.mid *.midi *.MID *.MIDI)");
    if (!path.isEmpty()) {
        importSmfIntoProject(path, /*append=*/true);
    }
}

bool MainWindow::importSmfIntoProject(const QString& smf_path, bool append) {
    setLoadProgress(10, QStringLiteral("SMFを読み込み中..."));
    SmfFile smf;
    Result r = SmfIO::readFile(smf_path.toStdString(), smf);
    if (!r) {
        clearLoadProgress();
        QMessageBox::critical(this, "SMF Load Failed", QString::fromStdString(r.error));
        return false;
    }
    setLoadProgress(35, QStringLiteral("トラックを展開中..."));

    // Song title: first non-empty SMF track name (conductor track carries it).
    std::string smf_title;
    for (const auto& tr : smf.tracks) {
        if (!tr.name.empty()) { smf_title = tr.name; break; }
    }

    if (!append) {
        engine_.stop();
        Project fresh;
        fresh.name = smf_title.empty() ? QFileInfo(smf_path).baseName().toStdString() : smf_title;
        fresh.sample_rate = 48000;
        fresh.ppqn = smf.ppqn;
        fresh.master_bus = {ChannelLayout::Stereo, 2, kMaskStereo, 0.0f};
        fresh.conductor = SmfIO::extractTempoMap(smf);
        fresh.conductor.ensureDefaults();
        project_ = std::move(fresh);
        current_project_path_.clear();
    } else if (project_.name == "Untitled" && !smf_title.empty()) {
        project_.name = smf_title;
    }

    // Instrument slot: reuse the first existing one (append), otherwise
    // prefer SURFGM/Surface if found in the system VST3 paths so the file
    // plays back with its intended programs; fall back to the builtin synth.
    std::string inst_id;
    if (!project_.instruments.empty()) {
        inst_id = project_.instruments.front().id;
    } else {
        bool made_vst3 = false;
        for (const auto& pi : Vst3Scanner::scanDefaultPaths(true)) {
            const std::string lname = [&] {
                std::string s = pi.name;
                for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                return s;
            }();
            if (lname.find("surfgm") != std::string::npos ||
                lname.find("surface") != std::string::npos) {
                InstrumentSlot slot;
                slot.id = "inst_surfgm";
                slot.name = pi.name.empty() ? "SURFGM_R1" : pi.name;
                slot.type = InstrumentType::Vst3;
                slot.plugin_path = pi.bundle_path;
                slot.class_id = pi.class_id;
                slot.state_file = "assets/states/inst_surfgm.vststate";
                inst_id = slot.id;
                project_.instruments.push_back(std::move(slot));
                made_vst3 = true;
                break;
            }
        }
        if (!made_vst3) {
            project_.instruments.push_back(
                {"inst_0", "Warm Poly Saw", InstrumentType::BuiltinSynth, "", "", "", 0});
            inst_id = "inst_0";
        }
    }

    static const char* kChColors[16] = {
        "#4A90E2", "#E67E22", "#2ECC71", "#9B59B6", "#E74C3C", "#1ABC9C",
        "#F39C12", "#3498DB", "#E91E63", "#00BCD4", "#8BC34A", "#FF9800",
        "#795548", "#607D8B", "#FF5722", "#3F51B5",
    };
    const std::string abs_path = QFileInfo(smf_path).absoluteFilePath().toStdString();
    int added = 0;
    for (uint8_t ch = 1; ch <= 16; ++ch) {
        MidiDocument doc = SmfIO::extractChannel(smf, ch);
        if (doc.events.empty()) continue;
        Track t;
        t.kind = TrackKind::Midi;
        // Unique id (appending a second interface's file reuses CH numbers)
        std::string base = "trk_ch" + std::to_string(ch / 10) + std::to_string(ch % 10);
        std::string tid = base;
        for (int suffix = 2; project_.findTrack(tid) != nullptr; ++suffix) {
            tid = base + "_" + std::to_string(suffix);
        }
        t.id = tid;
        t.name = !doc.track_name.empty()
                     ? doc.track_name
                     : ("CH" + std::string(ch < 10 ? "0" : "") + std::to_string(ch));
        t.color_hex = kChColors[(ch - 1) % 16];
        t.midi_file = abs_path;
        t.midi_channel = ch;
        t.instrument_id = inst_id;
        project_.tracks.push_back(std::move(t));
        ++added;
    }
    if (added == 0) {
        clearLoadProgress();
        QMessageBox::warning(this, "SMF Import", "No MIDI channel data found in the selected file.");
        return false;
    }
    if (append && project_.conductor.tempos.empty()) {
        project_.conductor = SmfIO::extractTempoMap(smf);
        project_.conductor.ensureDefaults();
    }
    if (project_.tracks.size() == static_cast<size_t>(added)) {
        project_.ppqn = smf.ppqn;
    }

    setLoadProgress(75, QStringLiteral("エンジンに読み込み中..."));
    reloadEngineAndUi();
    clearLoadProgress();
    addToRecentFiles(smf_path);
    statusBar()->showMessage(
        QString("Imported %1 SMF track(s) from %2").arg(added).arg(QFileInfo(smf_path).fileName()),
        5000);
    return true;
}

void MainWindow::ensureVst3StateFiles() {
    // Every VST3 instrument/FX slot must reference a .vststate asset so its
    // current parameters are written on save and restored on load. Slots
    // from older projects (or created without one) get the default path;
    // the engine assigns the same default when saving states directly.
    auto fix = [](std::string& state_file, const std::string& id) {
        if (state_file.empty()) state_file = "assets/states/" + id + ".vststate";
    };
    for (auto& slot : project_.instruments) {
        if (slot.type == InstrumentType::Vst3) fix(slot.state_file, slot.id);
    }
    for (auto& fx : project_.master_bus.fx_slots) fix(fx.state_file, fx.id);
    for (auto& trk : project_.tracks) {
        for (auto& fx : trk.fx_slots) fix(fx.state_file, fx.id);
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
    ensureVst3StateFiles();
    Result vsr = engine_.saveAllVst3States();
    if (!vsr) {
        QMessageBox::warning(this, "VST3 State Save Warning", QString::fromStdString(vsr.error));
    }
    Result r = Project::saveFile(current_project_path_, project_);
    if (!r) {
        QMessageBox::critical(this, "Save Failed", QString::fromStdString(r.error));
    } else {
        addToRecentFiles(QString::fromStdString(current_project_path_));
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
    { AudioClip c; c.file = "assets/audio/chime_mono.wav"; c.start_sample = sr / 2; t4.setSingleClip(c); }
    t4.channels = 1; t4.channel_layout = ChannelLayout::Mono; t4.channel_mask = kMaskMono;
    t4.pan_x = 0.6f; t4.pan_y = -0.5f; t4.volume_db = -3.0f; t4.color_hex = "#2ECC71";
    proj.tracks.push_back(t4);

    Track t5; t5.id = "trk_bed"; t5.kind = TrackKind::Audio; t5.name = "Surround 5.1 Bed";
    { AudioClip c; c.file = "assets/audio/bed_5_1.flac"; t5.setSingleClip(c); }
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
    // Stop the UI tick timer while the (modal) export dialog renders:
    // its progress callback pumps events, and onUiTick engine calls
    // would re-enter mutex_ already held by the render (deadlock).
    const bool ui_was_running = ui_timer_ && ui_timer_->isActive();
    if (ui_timer_) ui_timer_->stop();
    ExportDialog dlg(&engine_, this);
    dlg.exec();
    if (ui_was_running) ui_timer_->start();
}

void MainWindow::onExportSpectrogramVideo() {
    QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (ffmpeg.isEmpty()) {
        // Fallback: ffmpeg placed next to the Ethdaw executable
        const QString app_dir = QCoreApplication::applicationDirPath();
        for (const QString& cand : {app_dir + "/ffmpeg.exe", app_dir + "/ffmpeg"}) {
            if (QFileInfo::exists(cand)) { ffmpeg = cand; break; }
        }
    }
    if (ffmpeg.isEmpty()) {
        QMessageBox::critical(
            this, QStringLiteral("ffmpeg が見つかりません"),
            QStringLiteral("スペクトログラム動画の書き出しには ffmpeg が必要です。\n"
                           "ffmpeg をインストールし、PATH の通った場所に置いてください。"));
        return;
    }

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("スペクトログラム動画書き出し (MKV / FFV1 + FLAC)"));
    auto* form = new QFormLayout(&dlg);
    QString def_out;
    if (!project_.base_dir.empty()) {
        def_out = QString::fromStdString(project_.base_dir) + "/" +
                  QString::fromStdString(project_.name.empty() ? "ethdaw_video" : project_.name) +
                  ".mkv";
    } else {
        def_out = QDir::homePath() + "/ethdaw_video.mkv";
    }
    auto* path_edit = new QLineEdit(def_out, &dlg);
    auto* path_row = new QWidget(&dlg);
    auto* path_lay = new QHBoxLayout(path_row);
    path_lay->setContentsMargins(0, 0, 0, 0);
    path_lay->addWidget(path_edit, 1);
    auto* browse_btn = new QPushButton(QStringLiteral("参照..."), path_row);
    path_lay->addWidget(browse_btn);
    form->addRow(QStringLiteral("出力先"), path_row);
    connect(browse_btn, &QPushButton::clicked, this, [this, path_edit]() {
        const QString p = QFileDialog::getSaveFileName(
            this, QStringLiteral("動画を書き出す"), path_edit->text(),
            QStringLiteral("Matroska Video (*.mkv)"));
        if (!p.isEmpty()) path_edit->setText(p);
    });
    auto* res_combo = new QComboBox(&dlg);
    res_combo->addItem(QStringLiteral("640x480"), QSize(640, 480));
    res_combo->addItem(QStringLiteral("1280x720"), QSize(1280, 720));
    res_combo->addItem(QStringLiteral("1920x1080"), QSize(1920, 1080));
    res_combo->setCurrentIndex(1);
    form->addRow(QStringLiteral("解像度"), res_combo);
    auto* win_spin = new QSpinBox(&dlg);
    win_spin->setRange(1, 60);
    win_spin->setValue(1);
    win_spin->setSuffix(QStringLiteral(" 秒"));
    form->addRow(QStringLiteral("表示時間幅"), win_spin);
    auto* fps_spin = new QSpinBox(&dlg);
    fps_spin->setRange(15, 60);
    fps_spin->setValue(30);
    form->addRow(QStringLiteral("フレームレート (fps)"), fps_spin);
    auto* audio_chk = new QCheckBox(QStringLiteral("音声を含める (FLAC)"), &dlg);
    audio_chk->setChecked(true);
    form->addRow(QString(), audio_chk);
    // Live preview thumbnail + progress live in this same dialog (splash-sized)
    auto* thumb_lbl = new QLabel(QStringLiteral("プレビュー"), &dlg);
    thumb_lbl->setFixedSize(160, 120);
    thumb_lbl->setAlignment(Qt::AlignCenter);
    thumb_lbl->setStyleSheet("QLabel { background: #10131A; border: 1px solid #4A515E; color: #9AA4B2; }");
    auto* status_lbl = new QLabel(QStringLiteral("書き出し準備完了"), &dlg);
    status_lbl->setWordWrap(true);
    auto* export_bar = new QProgressBar(&dlg);
    export_bar->setRange(0, 1000);
    export_bar->setValue(0);
    auto* side_col = new QWidget(&dlg);
    auto* side_lay = new QVBoxLayout(side_col);
    side_lay->setContentsMargins(0, 0, 0, 0);
    side_lay->addWidget(status_lbl);
    side_lay->addWidget(export_bar);
    side_lay->addStretch(1);
    auto* preview_row = new QWidget(&dlg);
    auto* preview_lay = new QHBoxLayout(preview_row);
    preview_lay->setContentsMargins(0, 0, 0, 0);
    preview_lay->setSpacing(8);
    preview_lay->addWidget(thumb_lbl);
    preview_lay->addWidget(side_col, 1);
    form->addRow(preview_row);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    if (QPushButton* okb = buttons->button(QDialogButtonBox::Ok)) {
        okb->setText(QStringLiteral("書き出し"));
    }
    form->addRow(buttons);
    form->setSpacing(4);
    dlg.setFixedSize(480, 339); // splash-screen size
    dlg.setModal(true);

    bool export_started = false;
    bool cancel_requested = false;
    connect(buttons, &QDialogButtonBox::accepted, &dlg, [&]() { export_started = true; });
    connect(buttons, &QDialogButtonBox::rejected, &dlg, [&]() { cancel_requested = true; });
    dlg.show();
    while (!export_started && !cancel_requested) {
        QCoreApplication::processEvents();
        if (!dlg.isVisible()) { cancel_requested = true; break; }
        QThread::msleep(5);
    }
    if (cancel_requested || !export_started) return;
    struct DialogGuard { QDialog& d; ~DialogGuard() { d.close(); } } dlg_guard{dlg};
    path_edit->setEnabled(false);
    browse_btn->setEnabled(false);
    res_combo->setEnabled(false);
    win_spin->setEnabled(false);
    fps_spin->setEnabled(false);
    audio_chk->setEnabled(false);
    if (QPushButton* okb = buttons->button(QDialogButtonBox::Ok)) okb->setEnabled(false);

    QString out_path = path_edit->text().trimmed();
    if (out_path.isEmpty()) return;
    if (!out_path.endsWith(QStringLiteral(".mkv"), Qt::CaseInsensitive)) out_path += ".mkv";
    const QSize vsize = res_combo->currentData().toSize();
    const double win_sec = static_cast<double>(win_spin->value());
    const int fps = fps_spin->value();
    const bool with_audio = audio_chk->isChecked();

    engine_.pause();
    const bool ui_was_running = ui_timer_ && ui_timer_->isActive();
    if (ui_timer_) ui_timer_->stop();
    auto restore_timer = [&]() {
        if (ui_was_running && ui_timer_) ui_timer_->start();
    };

    // 1) Offline mixdown (same bounce as WAV export)
    status_lbl->setText(QStringLiteral("ミックスダウンをレンダリング中..."));
    AudioBuffer mix;
    ExportOptions opt;
    Result rr = engine_.renderOffline(mix, opt, [&](double p) {
        export_bar->setValue(static_cast<int>(p * 300.0));
        QCoreApplication::processEvents();
    });
    if (!rr) {
        restore_timer();
        QMessageBox::critical(this, QStringLiteral("レンダリング失敗"),
                              QString::fromStdString(rr.error));
        return;
    }
    if (mix.empty() || mix.sample_rate <= 0) {
        restore_timer();
        QMessageBox::warning(this, QStringLiteral("スペクトログラム動画"),
                             QStringLiteral("書き出す音声がありません。"));
        return;
    }
    const double duration = static_cast<double>(mix.numFrames()) /
                            static_cast<double>(mix.sample_rate);

    QTemporaryDir tmpdir;
    if (!tmpdir.isValid()) {
        restore_timer();
        QMessageBox::critical(this, QStringLiteral("動画書き出し"),
                              QStringLiteral("一時フォルダを作成できませんでした。"));
        return;
    }
    QString wav_path;
    if (with_audio) {
        wav_path = tmpdir.path() + "/audio.wav";
        Result wr = AudioIO::writeFile(wav_path.toStdString(), mix, AudioFileFormat::WavPcm24);
        if (!wr) {
            restore_timer();
            QMessageBox::critical(this, QStringLiteral("一時WAVの作成に失敗"),
                                  QString::fromStdString(wr.error));
            return;
        }
    }

    // 2) Per-channel spectrogram bands. Dense STFT (FFT 4096, hop 128) is
    //    computed per 30 s segment. Segments are precomputed up front when
    //    the estimated image memory fits (progress 32%..56%) so the encode
    //    loop never stalls on STFT work; otherwise computed lazily.
    status_lbl->setText(QStringLiteral("スペクトログラムを計算中..."));
    export_bar->setValue(320);
    const int nch = static_cast<int>(mix.numChannels());
    if (nch <= 0) {
        restore_timer();
        QMessageBox::warning(this, QStringLiteral("スペクトログラム動画"),
                             QStringLiteral("スペクトログラムを計算できませんでした。"));
        return;
    }
    const int band_base_h = vsize.height() / nch;
    std::vector<int> band_heights(static_cast<size_t>(nch), band_base_h);
    band_heights.back() = vsize.height() - band_base_h * (nch - 1);
    const std::vector<std::string> ch_names = channelNames(mix.layout, mix.numChannels());
    constexpr double kSegSec = 30.0;
    const int nseg = std::max(1, static_cast<int>(std::ceil(duration / kSegSec)));
    // Dense hop 128 normally; widen it just enough to bound precomputed
    // segment-image memory (~512 MB) on very long / many-channel exports.
    int hop = 128;
    {
        const double est_bytes = static_cast<double>(mix.numFrames()) / hop *
                                 vsize.height() * nch * 3.0;
        constexpr double kMaxSegBytes = 512.0 * 1024 * 1024;
        if (est_bytes > kMaxSegBytes) {
            hop = static_cast<int>(std::ceil(128.0 * est_bytes / kMaxSegBytes));
        }
    }
    auto compute_segment_image = [&](int c, int seg) -> QImage {
        const int64_t s0 =
            static_cast<int64_t>(std::llround(seg * kSegSec * mix.sample_rate));
        const int64_t s1 = std::min<int64_t>(
            static_cast<int64_t>(mix.numFrames()),
            s0 + static_cast<int64_t>(std::llround(kSegSec * mix.sample_rate)));
        if (s1 <= s0) return QImage();
        const float* ch = mix.channels[static_cast<size_t>(c)].data();
        std::vector<float> segmono(ch + s0, ch + s1);
        const SpectrogramData sd =
            computeSpectrogramFromMono(segmono, mix.sample_rate, 4096, hop);
        if (sd.frames <= 0) return QImage();
        return renderSpectrogramImage(sd, 0.0, sd.durationSeconds(), sd.frames,
                                      band_heights[static_cast<size_t>(c)]);
    };
    std::vector<std::vector<QImage>> seg_images;
    {
        // All segments are computed before encoding starts (progress
        // 32%..56%), so the encode loop itself never stalls on STFT work.
        (void)0;
        seg_images.assign(static_cast<size_t>(nch),
                          std::vector<QImage>(static_cast<size_t>(nseg)));
        int done = 0;
        const int units = std::max(1, nch * nseg);
        for (int c = 0; c < nch; ++c) {
            for (int seg = 0; seg < nseg; ++seg) {
                if (cancel_requested) {
                    restore_timer();
                    statusBar()->showMessage(QStringLiteral("動画書き出しをキャンセルしました"), 4000);
                    return;
                }
                status_lbl->setText(QStringLiteral("スペクトログラムを計算中 (ch %1, %2件目)...")
                                      .arg(c + 1).arg(done + 1));
                export_bar->setValue(320 + static_cast<int>(240.0 * done / units));
                QCoreApplication::processEvents();
                seg_images[static_cast<size_t>(c)][static_cast<size_t>(seg)] =
                    compute_segment_image(c, seg);
                ++done;
            }
        }
    }
    static const QImage kEmptyImage;
    auto get_segment_image = [&](int c, int seg) -> const QImage& {
        if (c >= 0 && seg >= 0 && c < nch && seg < nseg) {
            return seg_images[static_cast<size_t>(c)][static_cast<size_t>(seg)];
        }
        return kEmptyImage;
    };

    // 3) Encode frames through ffmpeg stdin (FFV1 video + FLAC audio in MKV)
    status_lbl->setText(QStringLiteral("動画をエンコード中 (FFV1)..."));
    QProcess proc;
    proc.setProgram(ffmpeg);
    QStringList args = {QStringLiteral("-y"), QStringLiteral("-f"), QStringLiteral("rawvideo"),
                        QStringLiteral("-pixel_format"), QStringLiteral("rgb24"),
                        QStringLiteral("-video_size"),
                        QStringLiteral("%1x%2").arg(vsize.width()).arg(vsize.height()),
                        QStringLiteral("-framerate"), QString::number(fps),
                        QStringLiteral("-i"), QStringLiteral("pipe:0")};
    if (with_audio) args += {QStringLiteral("-i"), wav_path};
    args += {QStringLiteral("-map"), QStringLiteral("0:v")};
    if (with_audio) args += {QStringLiteral("-map"), QStringLiteral("1:a")};
    args += {QStringLiteral("-c:v"), QStringLiteral("ffv1"), QStringLiteral("-level"),
             QStringLiteral("3"), QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p")};
    if (with_audio) args += {QStringLiteral("-c:a"), QStringLiteral("flac")};
    args += {out_path};
    proc.setArguments(args);
    // ffmpeg stdout/stderr go to files, never pipes: a full stderr pipe
    // (per-frame progress output) can otherwise block the encoder forever.
    proc.setStandardOutputFile(tmpdir.path() + "/ffmpeg.out");
    proc.setStandardErrorFile(tmpdir.path() + "/ffmpeg.err");
    proc.start();
    if (!proc.waitForStarted(5000)) {
        restore_timer();
        QMessageBox::critical(this, QStringLiteral("ffmpeg の起動に失敗"),
                              QString::fromStdString(proc.errorString().toStdString()));
        return;
    }

    const int total = std::max(1, static_cast<int>(std::ceil(duration * fps)));
    auto fmtTime = [](double s) {
        const int m = static_cast<int>(s) / 60;
        const int sec = static_cast<int>(s) % 60;
        return QStringLiteral("%1:%2").arg(m).arg(sec, 2, 10, QChar('0'));
    };
    bool cancelled = false;
    bool failed = false;
    // Frame layout: left 2/3 scrolling spectrogram, right 1/3 oscilloscope.
    const int spec_w = vsize.width() * 2 / 3;
    const int scope_x = spec_w;
    const int scope_w = vsize.width() - spec_w;
    for (int f = 0; f < total; ++f) {
        if (cancel_requested) { cancelled = true; break; }
        const double t = static_cast<double>(f) / static_cast<double>(fps);
        // Continuous scroll: window [t-win_sec, t] fills the frame width.
        const double w0 = std::max(0.0, t - win_sec);
        const double w1 = t;
        QImage frame(vsize.width(), vsize.height(), QImage::Format_RGB888);
        frame.fill(QColor(0, 0, 4));
        {
            QPainter p(&frame);
            int y = 0;
            for (int c = 0; c < nch; ++c) {
                const int bh = band_heights[static_cast<size_t>(c)];
                const QRect band(0, y, spec_w, bh);
                p.fillRect(band, QColor(0, 0, 4));
                if (w1 > w0) {
                    const int seg0 = static_cast<int>(std::floor(w0 / kSegSec));
                    const int seg1 = static_cast<int>(
                        std::floor(std::max(w0, w1 - 1e-9) / kSegSec));
                    for (int seg = seg0; seg <= seg1; ++seg) {
                        const double seg_start = seg * kSegSec;
                        const double seg_end = std::min(seg_start + kSegSec, duration);
                        if (seg_end <= seg_start) continue;
                        const QImage& img = get_segment_image(c, seg);
                        if (img.isNull()) continue;
                        const double lo = std::max(w0, seg_start);
                        const double hi = std::min(w1, seg_end);
                        if (hi <= lo) continue;
                        const int dst_x0 = static_cast<int>(
                            (lo - w0) / (w1 - w0) * spec_w);
                        const int dst_x1 = std::clamp(static_cast<int>(
                            (hi - w0) / (w1 - w0) * spec_w), 0, spec_w);
                        const int src_x0 = static_cast<int>(
                            (lo - seg_start) / (seg_end - seg_start) * img.width());
                        const int src_x1 = std::clamp(static_cast<int>(
                            (hi - seg_start) / (seg_end - seg_start) * img.width()),
                            0, img.width());
                        if (dst_x1 > dst_x0 && src_x1 > src_x0) {
                            p.drawImage(QRect(dst_x0, y, dst_x1 - dst_x0, bh), img,
                                        QRect(src_x0, 0, src_x1 - src_x0, img.height()));
                        }
                    }
                }
                if (c < static_cast<int>(ch_names.size())) {
                    p.fillRect(8, y + 5, 76, 20, QColor(0, 0, 0, 150));
                    p.setPen(QColor(230, 230, 230));
                    p.setFont(QFont(QStringLiteral("Sans"), 10));
                    p.drawText(QRect(13, y + 5, 70, 20), Qt::AlignVCenter | Qt::AlignLeft,
                               QString::fromStdString(ch_names[static_cast<size_t>(c)]));
                }
                // Oscilloscope pane (right 1/3): min/max waveform of this
                // channel over the same [w0, w1] window, drawn pixel-wise.
                {
                    QImage scope(scope_w, bh, QImage::Format_RGB888);
                    scope.fill(QColor(3, 10, 6));
                    const int cy = bh / 2;
                    const int half_h = std::max(1, bh / 2 - 4);
                    const float* chp = mix.channels[static_cast<size_t>(c)].data();
                    const int64_t s_end = std::min<int64_t>(
                        static_cast<int64_t>(mix.numFrames()),
                        static_cast<int64_t>(std::llround(w1 * mix.sample_rate)));
                    const int64_t s_start = std::min<int64_t>(
                        s_end, static_cast<int64_t>(std::llround(w0 * mix.sample_rate)));
                    for (int px = 0; px < scope_w; ++px) {
                        uchar* row0 = scope.scanLine(cy) + static_cast<size_t>(px) * 3;
                        row0[0] = 10; row0[1] = 34; row0[2] = 20; // center line
                        if (s_end <= s_start) continue;
                        const int64_t f0 = s_start + (s_end - s_start) * px / scope_w;
                        const int64_t f1 = std::min(
                            s_end, std::max(f0 + 1, s_start + (s_end - s_start) * (px + 1) / scope_w));
                        float mn = 1.0f, mx = -1.0f;
                        for (int64_t f = f0; f < f1; ++f) {
                            const float v = chp[static_cast<size_t>(f)];
                            mn = std::min(mn, v);
                            mx = std::max(mx, v);
                        }
                        if (mx < mn) continue;
                        int y_hi = cy - static_cast<int>(std::clamp(mx, -1.0f, 1.0f) * half_h);
                        int y_lo = cy - static_cast<int>(std::clamp(mn, -1.0f, 1.0f) * half_h);
                        y_hi = std::clamp(y_hi, 0, bh - 1);
                        y_lo = std::clamp(y_lo, 0, bh - 1);
                        const int y_mid = std::clamp((y_hi + y_lo) / 2, 0, bh - 1);
                        for (int yy = y_hi; yy <= y_lo; ++yy) {
                            uchar* pxp = scope.scanLine(yy) + static_cast<size_t>(px) * 3;
                            if (yy == y_mid) {
                                pxp[0] = 150; pxp[1] = 255; pxp[2] = 180;
                            } else {
                                pxp[0] = 34; pxp[1] = 170; pxp[2] = 80;
                            }
                        }
                    }
                    p.drawImage(scope_x, y, scope);
                }
                y += bh;
                if (c + 1 < nch) {
                    p.setPen(QColor(70, 76, 88));
                    p.drawLine(0, y - 1, vsize.width(), y - 1);
                }
            }
            p.setPen(QColor(70, 76, 88));
            p.drawLine(spec_w, 0, spec_w, vsize.height());
            p.setPen(QPen(QColor(235, 77, 75), 2));
            p.drawLine(vsize.width() - 2, 0, vsize.width() - 2, vsize.height());
            p.fillRect(scope_x + 6, 8, scope_w - 12, 26, QColor(0, 0, 0, 160));
            p.setPen(QColor(230, 230, 230));
            p.setFont(QFont(QStringLiteral("Sans"), 11));
            p.drawText(QRect(scope_x + 12, 8, scope_w - 24, 26),
                       Qt::AlignVCenter | Qt::AlignRight,
                       fmtTime(t) + " / " + fmtTime(duration));
        }
        const qint64 written = proc.write(reinterpret_cast<const char*>(frame.constBits()),
                                          frame.sizeInBytes());
        if (written < 0) { failed = true; break; }
        // Backpressure: pace generation to encoder consumption instead of
        // buffering unbounded video data in memory (progress stays live).
        while (proc.bytesToWrite() > 16 * 1024 * 1024) {
            proc.waitForBytesWritten(100);
            QCoreApplication::processEvents();
            export_bar->setValue(560 + static_cast<int>(440.0 * f / total));
            if (cancel_requested) { cancelled = true; break; }
        }
        if (cancelled) break;
        export_bar->setValue(560 + static_cast<int>(440.0 * f / total));
        status_lbl->setText(QStringLiteral("動画をエンコード中... %1 / %2 フレーム")
                                .arg(f + 1).arg(total));
        if ((f & 15) == 0) {
            thumb_lbl->setPixmap(QPixmap::fromImage(frame.scaled(
                160, 120, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
            QCoreApplication::processEvents();
        }
    }

    if (cancelled) {
        proc.kill();
        proc.waitForFinished(3000);
        QFile::remove(out_path);
        restore_timer();
        statusBar()->showMessage(QStringLiteral("動画書き出しをキャンセルしました"), 4000);
        return;
    }
    proc.closeWriteChannel();
    if (failed || !proc.waitForFinished(-1) || proc.exitCode() != 0) {
        restore_timer();
        QString err;
        {
            QFile ef(tmpdir.path() + "/ffmpeg.err");
            if (ef.open(QIODevice::ReadOnly)) err = QString::fromUtf8(ef.readAll()).right(2000);
        }
        QMessageBox::critical(this, QStringLiteral("動画書き出しに失敗"),
                              QStringLiteral("ffmpeg エラー:\n") + err);
        return;
    }
    export_bar->setValue(1000);
    restore_timer();
    statusBar()->showMessage(QStringLiteral("動画を書き出しました: ") + out_path, 6000);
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

// Splash-sized progress dialog shared by freeze operations (video-export format)
struct SplashProgressDialog {
    QDialog dlg;
    QLabel* thumb = nullptr;
    QLabel* status = nullptr;
    QProgressBar* bar = nullptr;
    bool cancelled = false;
    explicit SplashProgressDialog(QWidget* parent, const QString& title) : dlg(parent) {
        dlg.setWindowTitle(title);
        dlg.setFixedSize(480, 339);
        dlg.setModal(true);
        auto* lay = new QVBoxLayout(&dlg);
        lay->setContentsMargins(10, 10, 10, 10);
        auto* row = new QHBoxLayout();
        thumb = new QLabel(QStringLiteral("プレビュー"), &dlg);
        thumb->setFixedSize(160, 120);
        thumb->setAlignment(Qt::AlignCenter);
        thumb->setStyleSheet("QLabel { background: #10131A; border: 1px solid #4A515E; color: #9AA4B2; }");
        auto* side = new QWidget(&dlg);
        auto* sv = new QVBoxLayout(side);
        sv->setContentsMargins(0, 0, 0, 0);
        status = new QLabel(&dlg);
        status->setWordWrap(true);
        bar = new QProgressBar(&dlg);
        bar->setRange(0, 1000);
        bar->setValue(0);
        sv->addWidget(status);
        sv->addWidget(bar);
        sv->addStretch(1);
        row->addWidget(thumb);
        row->addWidget(side, 1);
        lay->addLayout(row);
        lay->addStretch(1);
        auto* btns = new QHBoxLayout();
        btns->addStretch(1);
        auto* cancel_btn = new QPushButton(QStringLiteral("キャンセル"), &dlg);
        QObject::connect(cancel_btn, &QPushButton::clicked, &dlg, [this]() { cancelled = true; });
        btns->addWidget(cancel_btn);
        lay->addLayout(btns);
        dlg.show();
    }
    void setProgress(int permil, const QString& text) {
        bar->setValue(std::clamp(permil, 0, 1000));
        status->setText(text);
    }
    void setWaveform(const AudioBuffer& buf) {
        thumb->setPixmap(QPixmap::fromImage(renderMonoWaveformImage(buf, 160, 120)));
    }
    void close() { dlg.close(); }
};

void MainWindow::onFreezeMidiTracks() {
    // Snapshot MIDI tracks first (project_ changes during the loop)
    std::vector<std::pair<std::string, std::string>> targets; // (id, name)
    for (const auto& t : project_.tracks) {
        if (t.kind == TrackKind::Midi) targets.emplace_back(t.id, t.name);
    }
    if (targets.empty()) {
        QMessageBox::information(this, "Freeze", "No MIDI tracks to render.");
        return;
    }
    freezeTracks(targets, QStringLiteral("Render MIDI Tracks to Audio (Freeze)"));
}

void MainWindow::onFreezeSelectedTracks() {
    std::vector<std::pair<std::string, std::string>> targets;
    for (const auto& t : project_.tracks) {
        if (t.kind == TrackKind::Midi && t.selected) targets.emplace_back(t.id, t.name);
    }
    if (targets.empty()) {
        statusBar()->showMessage(QStringLiteral("選択トラックがありません（Sボタンで選択してください）"), 3000);
        return;
    }
    freezeTracks(targets, QStringLiteral("選択トラックをフリーズ"));
}

void MainWindow::freezeTracks(const std::vector<std::pair<std::string, std::string>>& targets,
                              const QString& confirm_title) {
    const auto reply = QMessageBox::question(
        this, confirm_title,
        QString("Render each of the %1 MIDI track(s) to a WAV audio track, "
                "then mute the original MIDI tracks?\n"
                "Heavy plugins render one track at a time (offline), so this "
                "can lighten playback load afterwards.")
            .arg(targets.size()),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (reply != QMessageBox::Yes) return;

    const QDir project_dir = current_project_path_.empty()
                                 ? QDir::current()
                                 : QFileInfo(QString::fromStdString(current_project_path_)).absolutePath();
    const QDir frozen_dir(project_dir.filePath("assets/audio/frozen"));
    QDir().mkpath(frozen_dir.absolutePath());

    engine_.stop();
    const bool ui_was_running = ui_timer_ && ui_timer_->isActive();
    if (ui_timer_) ui_timer_->stop();
    SplashProgressDialog dlg(this, confirm_title);
    const int total = static_cast<int>(targets.size());
    int done = 0;
    int idx = 0;
    bool cancelled = false;
    for (const auto& [tid, tname] : targets) {
        ++idx;
        if (dlg.cancelled) { cancelled = true; break; }
        const int base = (idx - 1) * 1000 / std::max(1, total);
        dlg.setProgress(base, QStringLiteral("フリーズ中 (%1/%2): %3 ...")
                                  .arg(idx).arg(total).arg(QString::fromStdString(tname)));
        QApplication::processEvents();

        ExportOptions opt;
        opt.only_track_id = tid;
        opt.tail_seconds = 1.0;
        opt.block_size = 512;
        opt.file_format = AudioFileFormat::WavFloat32;
        AudioBuffer buf;
        QElapsedTimer throttle;
        throttle.start();
        Result rr = engine_.renderOffline(buf, opt, [&](double p) {
            if (throttle.elapsed() < 100) return;
            throttle.restart();
            dlg.setProgress(base + static_cast<int>(p * 1000.0 / std::max(1, total)),
                            QStringLiteral("レンダリング中... %1%")
                                .arg(static_cast<int>(p * 100.0)));
            QApplication::processEvents();
        });
        if (!rr) {
            QMessageBox::warning(this, "Freeze",
                                 QString("Failed to render track %1:\n%2")
                                     .arg(QString::fromStdString(tname))
                                     .arg(QString::fromStdString(rr.error)));
            continue;
        }
        dlg.setWaveform(buf);
        if (dlg.cancelled) { cancelled = true; break; }
        // File name: sanitized track id + index to stay unique on re-freeze
        const QString file_name = QString("frozen_%1.wav").arg(QString::fromStdString(tid));
        const QString abs_path = frozen_dir.filePath(file_name);
        Result wr = AudioIO::writeFile(abs_path.toStdString(), buf, AudioFileFormat::WavFloat32);
        if (!wr) {
            QMessageBox::warning(this, "Freeze",
                                 QString("Failed to write %1:\n%2").arg(abs_path)
                                     .arg(QString::fromStdString(wr.error)));
            continue;
        }

        Track* orig = project_.findTrack(tid);
        Track at;
        at.kind = TrackKind::Audio;
        {
            std::string base = "trk_frz_" + tid;
            std::string aid = base;
            for (int suffix = 2; project_.findTrack(aid) != nullptr; ++suffix) {
                aid = base + "_" + std::to_string(suffix);
            }
            at.id = aid;
        }
        at.name = tname + " (frozen)";
        at.color_hex = orig ? orig->color_hex : "#4A90E2";
        { AudioClip c;
          c.file = current_project_path_.empty()
                       ? abs_path.toStdString()
                       : project_dir.relativeFilePath(abs_path).toStdString();
          at.setSingleClip(c); }
        at.channels = static_cast<uint32_t>(buf.numChannels());
        at.channel_layout = buf.layout;
        at.channel_mask = buf.channel_mask;
        if (orig) orig->mute = true; // before push_back may reallocate tracks
        project_.tracks.push_back(at);

        engine_.setTrackMute(tid, true);
        ++done;
    }

    if (ui_was_running) ui_timer_->start();
    dlg.close();
    reloadEngineAndUi();
    if (cancelled) {
        statusBar()->showMessage(
            QStringLiteral("フリーズをキャンセルしました (%1/%2 完了)").arg(done).arg(total), 4000);
    } else {
        QMessageBox::information(
            this, "Freeze Complete",
            QString("Rendered %1 track(s) to audio under assets/audio/frozen/. "
                    "Original MIDI tracks are muted (unmute to edit again).")
                .arg(done));
    }
}

void MainWindow::applyInstrumentToAllMidiTracks() {
    if (!apply_inst_combo_ || apply_inst_combo_->currentIndex() < 0) return;
    const std::string iid = apply_inst_combo_->currentData().toString().toStdString();
    if (iid.empty()) return;
    int n = 0;
    for (auto& t : project_.tracks) {
        if (t.kind != TrackKind::Midi) continue;
        t.instrument_id = iid;
        auto& extra = t.instrument_ids_extra;
        extra.erase(std::remove(extra.begin(), extra.end(), iid), extra.end());
        ++n;
    }
    if (n == 0) {
        statusBar()->showMessage("MIDIトラックがありません", 3000);
        return;
    }
    reloadEngineAndUi();
    statusBar()->showMessage(QString::fromUtf8("全MIDIトラック(%1)の1番目の楽器を適用しました").arg(n), 4000);
}

void MainWindow::freezeSingleTrack(const std::string& track_id) {
    Track* orig0 = project_.findTrack(track_id);
    if (!orig0 || orig0->kind != TrackKind::Midi) return;
    const std::string tname = orig0->name;

    const QDir project_dir = current_project_path_.empty()
                                 ? QDir::current()
                                 : QFileInfo(QString::fromStdString(current_project_path_)).absolutePath();
    const QDir frozen_dir(project_dir.filePath("assets/audio/frozen"));
    QDir().mkpath(frozen_dir.absolutePath());

    engine_.stop();
    // Stop the UI tick timer during the offline render: the progress
    // callback pumps events, and onUiTick would re-enter engine calls
    // that lock the same mutex renderOffline already holds (deadlock).
    const bool ui_was_running = ui_timer_ && ui_timer_->isActive();
    if (ui_timer_) ui_timer_->stop();

    ExportOptions opt;
    opt.only_track_id = track_id;
    opt.tail_seconds = 1.0;
    opt.block_size = 512;
    opt.file_format = AudioFileFormat::WavFloat32;

    SplashProgressDialog dlg(this, QStringLiteral("フリーズ: ") +
                                       QString::fromStdString(tname));

    AudioBuffer buf;
    QElapsedTimer progTimer;
    progTimer.start();
    Result rr = engine_.renderOffline(buf, opt, [&dlg, &progTimer](double p) {
        // Throttle GUI pumping: renderOffline calls back per block, and
        // processEvents() on every block starves the render itself.
        if (progTimer.elapsed() < 100) return;
        progTimer.restart();
        dlg.setProgress(static_cast<int>(std::clamp(p, 0.0, 1.0) * 1000.0),
                        QStringLiteral("レンダリング中... %1%")
                            .arg(static_cast<int>(std::clamp(p, 0.0, 1.0) * 100.0)));
        QApplication::processEvents();
    });
    if (ui_was_running) ui_timer_->start();
    if (rr) {
        dlg.setWaveform(buf);
        dlg.setProgress(1000, QStringLiteral("書き込み中..."));
        QApplication::processEvents();
    }
    if (dlg.cancelled) {
        statusBar()->showMessage(QStringLiteral("フリーズをキャンセルしました"), 3000);
        return;
    }
    if (!rr) {
        QMessageBox::warning(this, "Freeze",
                             QString("Failed to render track %1:\n%2")
                                 .arg(QString::fromStdString(tname))
                                 .arg(QString::fromStdString(rr.error)));
        return;
    }

    const QString file_name = QString("frozen_%1.wav").arg(QString::fromStdString(track_id));
    const QString abs_path = frozen_dir.filePath(file_name);
    Result wr = AudioIO::writeFile(abs_path.toStdString(), buf, AudioFileFormat::WavFloat32);
    if (!wr) {
        QMessageBox::warning(this, "Freeze",
                             QString("Failed to write %1:\n%2").arg(abs_path)
                                 .arg(QString::fromStdString(wr.error)));
        return;
    }

    auto it = std::find_if(project_.tracks.begin(), project_.tracks.end(),
                           [&](const Track& t) { return t.id == track_id; });
    if (it == project_.tracks.end()) return;

    Track at;
    at.kind = TrackKind::Audio;
    {
        std::string base = "trk_frz_" + track_id;
        std::string aid = base;
        for (int suffix = 2; project_.findTrack(aid) != nullptr; ++suffix) {
            aid = base + "_" + std::to_string(suffix);
        }
        at.id = aid;
    }
    at.name = tname + " (frozen)";
    at.color_hex = it->color_hex;
    at.mute = true; // inserted muted; unmute after muting the MIDI track
    { AudioClip c;
      c.file = current_project_path_.empty()
                   ? abs_path.toStdString()
                   : project_dir.relativeFilePath(abs_path).toStdString();
      at.setSingleClip(c); }
    at.channels = static_cast<uint32_t>(buf.numChannels());
    at.channel_layout = buf.layout;
    at.channel_mask = buf.channel_mask;

    it->mute = true; // before insert may reallocate tracks
    project_.tracks.insert(it + 1, at);

    reloadEngineAndUi();
    statusBar()->showMessage(
        QString("Frozen: %1 (ミュートしたWAVEトラックを下に挿入しました)").arg(QString::fromStdString(tname)),
        6000);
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
    { AudioClip c; c.file = wav_path.toStdString(); t.setSingleClip(c); }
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

WaveEditorWindow* MainWindow::openWaveEditor(const QString& track_id, int clip_idx) {
    std::string sid = track_id.toStdString();
    Track* trk = project_.findTrack(sid);
    if (!trk || trk->kind != TrackKind::Audio) return nullptr;
    if (clip_idx < 0 || clip_idx >= static_cast<int>(trk->clips.size())) return nullptr;
    const std::string skey = sid + "#" + std::to_string(clip_idx);

    auto eit = wave_editors_.find(skey);
    if (eit != wave_editors_.end() && eit->second) {
        eit->second->show();
        eit->second->raise();
        eit->second->activateWindow();
        return eit->second;
    }

    WaveEditSession* session = nullptr;
    bool deferred_load = false;
    auto sit = wave_sessions_.find(skey);
    if (sit != wave_sessions_.end() && sit->second) {
        session = sit->second;
    } else {
        // Show the window first (with "Loading..."), then load the buffer in
        // the next event-loop turn: the copy and peak-pyramid rebuild stall.
        AudioBuffer buf;
        buf.allocate(trk->channels > 0 ? trk->channels : 2, 0, project_.sample_rate,
                     trk->channel_layout, trk->channel_mask);
        std::string resolved_audio =
            project_.resolveAssetPath(trk->clips[static_cast<size_t>(clip_idx)].file);
        session = new WaveEditSession(sid, trk->name, buf, resolved_audio, this);
        session->setClipIndex(clip_idx);
        wave_sessions_[skey] = session;
        deferred_load = true;

        // Live sync from Wave Editor -> MixerEngine & Timeline!
        connect(session, &WaveEditSession::bufferChanged, this, [this, sid, session]() {
            engine_.updateAudioBuffer(sid, session->buffer(), session->clipIndex());
            timeline_->rebuildCache();
        });
    }

    auto* win = new WaveEditorWindow(session, this);
    wave_editors_[skey] = win;
    connect(win, &WaveEditorWindow::audioSaved, this, [this](const QString& tid, int cidx, const QString& path) {
        if (Track* t = project_.findTrack(tid.toStdString())) {
            QString rel = path;
            if (!project_.base_dir.empty()) {
                QDir base(QString::fromStdString(project_.base_dir));
                const QString bp = base.absolutePath();
                if (path.startsWith(bp + "/") || path.startsWith(bp + "\\")) {
                    rel = base.relativeFilePath(path);
                }
            }
            if (cidx >= 0 && cidx < static_cast<int>(t->clips.size())) {
                t->clips[static_cast<size_t>(cidx)].file = rel.toStdString();
            }
            reloadEngineAndUi();
        }
        statusBar()->showMessage("Audio asset saved: " + path, 3500);
    });
    connect(win, &QObject::destroyed, this, [this, skey]() {
        wave_editors_.erase(skey);
    });
    connect(win, &WaveEditorWindow::playRequested, this, &MainWindow::onPlay);
    connect(win, &WaveEditorWindow::pauseRequested, this, &MainWindow::onPause);
    connect(win, &WaveEditorWindow::playRangeRequested, this,
            [this, sid, clip_idx](qint64 s, qint64 e, bool has_sel) {
                if (has_sel && e > s) {
                    int64_t base = 0;
                    if (Track* t = project_.findTrack(sid)) {
                        if (clip_idx >= 0 && clip_idx < static_cast<int>(t->clips.size())) {
                            base = t->clips[static_cast<size_t>(clip_idx)].start_sample +
                                   t->clips[static_cast<size_t>(clip_idx)].trim_start_sample;
                        }
                    }
                    seekToSample(base + static_cast<int64_t>(s));
                    engine_.setLoop(true, base + static_cast<int64_t>(s),
                                    base + static_cast<int64_t>(e));
                    selection_loop_active_ = true;
                    if (loop_btn_) loop_btn_->setChecked(true);
                }
                onPlay();
            });
    connect(win, &WaveEditorWindow::stopRequested, this, [this]() {
        if (selection_loop_active_) {
            engine_.setLoop(false, 0, 0);
            selection_loop_active_ = false;
            if (loop_btn_) loop_btn_->setChecked(false);
        }
        onStop();
    });

    if (deferred_load) {
        win->waveWidget()->setLoading(true);
        QPointer<WaveEditorWindow> guard = win;
        // Start loading only after "Loading..." has actually been painted,
        // otherwise a 0ms timer can win the race against the first paint.
        connect(win->waveWidget(), &WaveEditorWidget::firstPaintDone, this,
                [this, sid, clip_idx, session, guard]() {
                    if (!guard) return;
                    AudioBuffer buf;
                    if (!engine_.getAudioClipBuffer(sid, static_cast<size_t>(clip_idx), buf)) {
                        if (Track* t = project_.findTrack(sid)) {
                            buf.allocate(t->channels > 0 ? t->channels : 2, 0, project_.sample_rate,
                                         t->channel_layout, t->channel_mask);
                        }
                    }
                    session->setInitialBuffer(std::move(buf));
                    if (guard) {
                        guard->waveWidget()->zoomFit();
                        guard->waveWidget()->setLoading(false);
                    }
                });
    }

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
    std::vector<std::string> scan_errors;
    auto found = Vst3Scanner::scanDefaultPaths(true, &scan_errors);
    int added = registerVst3Plugins(found);
    QString msg = QString("Found %1 instrument(s), added %2 new slot(s).").arg(found.size()).arg(added);
    if (!scan_errors.empty()) {
        msg += QString("\n\n%1 bundle(s) failed to load:\n%2")
                   .arg(static_cast<int>(scan_errors.size()))
                   .arg(QString::fromStdString(scan_errors.front()));
    }
    QMessageBox::information(this, "System VST3 Scan Complete", msg);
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
    return openVst3NativeEditorByInstId(QString::fromStdString(trk->instrument_id));
}

Vst3EditorWindow* MainWindow::openVst3NativeEditorByInstId(const QString& inst_id) {
    const InstrumentSlot* slot = project_.findInstrument(inst_id.toStdString());
    if (!slot || !engine_.isInstrumentVst3(slot->id)) return nullptr;

    auto eit = vst3_editors_.find(slot->id);
    if (eit != vst3_editors_.end() && eit->second) {
        eit->second->show();
        eit->second->raise();
        eit->second->activateWindow();
        rebuildPluginBar();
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
    connect(win, &Vst3EditorWindow::stateLoaded, this, [this](const QString&, const QString& path) {
        statusBar()->showMessage("Loaded VST3 state: " + path, 3500);
    });
    connect(win, &QObject::destroyed, this, [this, iid]() {
        vst3_editors_.erase(iid);
        rebuildPluginBar();
    });
    win->show();
    rebuildPluginBar();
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

const FxSlot* MainWindow::findFxSlot(const std::string& fx_id) const {
    for (const auto& fx : project_.master_bus.fx_slots) {
        if (fx.id == fx_id) return &fx;
    }
    for (const auto& trk : project_.tracks) {
        for (const auto& fx : trk.fx_slots) {
            if (fx.id == fx_id) return &fx;
        }
    }
    return nullptr;
}

Vst3EditorWindow* MainWindow::openFxEditor(const std::string& fx_id) {
    startAudioDeviceIfNeeded();
    const FxSlot* fx = findFxSlot(fx_id);
    if (!fx || !engine_.hasFxInstance(fx_id)) return nullptr;

    const std::string key = "fx:" + fx_id;
    auto eit = vst3_editors_.find(key);
    if (eit != vst3_editors_.end() && eit->second) {
        eit->second->show();
        eit->second->raise();
        eit->second->activateWindow();
        rebuildPluginBar();
        return eit->second;
    }

    vst3::IPlugView* view = engine_.createFxPlugView(fx_id);
    if (!view) return nullptr;

    InstrumentSlot tmp;
    tmp.id = fx_id;
    tmp.name = fx->name;
    tmp.type = InstrumentType::Vst3;
    tmp.plugin_path = fx->plugin_path;
    tmp.class_id = fx->class_id;
    tmp.state_file = fx->state_file;
    std::string resolved_state = fx->state_file.empty() ? "" : project_.resolveAssetPath(fx->state_file);
    auto* win = new Vst3EditorWindow(&engine_, tmp, resolved_state, this);
    bool attached = win->attachView(view);
    view->release();
    if (!attached) {
        delete win;
        return nullptr;
    }

    vst3_editors_[key] = win;
    win->setAttribute(Qt::WA_DeleteOnClose);
    connect(win, &Vst3EditorWindow::stateSaved, this, [this](const QString&, const QString& path) {
        statusBar()->showMessage("Saved VST3 FX state: " + path, 3500);
    });
    connect(win, &Vst3EditorWindow::stateLoaded, this, [this](const QString&, const QString& path) {
        statusBar()->showMessage("Loaded VST3 FX state: " + path, 3500);
    });
    connect(win, &QObject::destroyed, this, [this, key]() {
        vst3_editors_.erase(key);
        rebuildPluginBar();
    });
    win->show();
    rebuildPluginBar();
    return win;
}

void MainWindow::openFxChainDialog(const std::string& track_id) {
    startAudioDeviceIfNeeded();
    Track* trk = track_id.empty() ? nullptr : project_.findTrack(track_id);
    if (!track_id.empty() && !trk) return;
    std::vector<FxSlot> chain = trk ? trk->fx_slots : project_.master_bus.fx_slots;

    std::vector<Vst3PluginInfo> available;
    for (auto& pi : Vst3Scanner::scanDefaultPaths(false)) {
        if (pi.is_fx) available.push_back(std::move(pi));
    }

    const QString title = trk ? ("FXチェーン: " + QString::fromStdString(trk->name))
                              : QString("FXチェーン: Master Bus");
    FxChainDialog dlg(title, chain, available, this);
    dlg.setEditorCallback([this](const std::string& fx_id) { openFxEditor(fx_id); });
    if (dlg.exec() != QDialog::Accepted) return;

    std::vector<FxSlot> edited = dlg.chain();
    // Assign ids / default state paths to newly added slots.
    std::set<std::string> used_ids;
    for (const auto& t : project_.tracks)
        for (const auto& f : t.fx_slots) used_ids.insert(f.id);
    for (const auto& f : project_.master_bus.fx_slots) used_ids.insert(f.id);
    int counter = 1;
    for (auto& fx : edited) {
        if (fx.id.empty()) {
            std::string nid;
            do {
                nid = "fx_" + std::to_string(counter++);
            } while (used_ids.count(nid));
            fx.id = nid;
            used_ids.insert(nid);
        }
        if (fx.state_file.empty()) {
            fx.state_file = "assets/states/" + fx.id + ".vststate";
        }
    }

    if (trk) trk->fx_slots = edited;
    else project_.master_bus.fx_slots = edited;
    reloadEngineAndUi();

    const int pending = dlg.pendingEditorIndex();
    if (pending >= 0 && pending < static_cast<int>(edited.size())) {
        openFxEditor(edited[static_cast<size_t>(pending)].id);
    }
}

QWidget* MainWindow::openInstrumentEditor(const QString& track_id) {
    Track* trk = project_.findTrack(track_id.toStdString());
    if (!trk) return nullptr;
    return openInstrumentEditorByInstId(QString::fromStdString(trk->instrument_id));
}

QWidget* MainWindow::openInstrumentEditorByInstId(const QString& inst_id) {
    // Ensure the audio device is running so in-plugin auditions are audible
    // even while the transport is stopped.
    startAudioDeviceIfNeeded();
    // 1. Prefer native VST3 IPlugView GUI when available
    if (Vst3EditorWindow* native_win = openVst3NativeEditorByInstId(inst_id)) {
        return native_win;
    }
    // 2. Graceful fallback to generic parameter & .vststate dialog
    return openInstrumentDialogByInstId(inst_id);
}

void MainWindow::reloadEngineAndUi() {
    closeAllEditors();
    // Flush deferred deletions (MIDI/Wave editors) and any pending
    // plugin messages while the old instances are still alive, before
    // loadProject below frees them.
    QCoreApplication::processEvents();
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
    rebuildPluginBar();
    updateWindowTitle();
}

void MainWindow::rebuildPluginBar() {
    if (!plugin_bar_layout_) return;
    // Clear the whole row and rebuild (label included) to avoid stale
    // buttons from previous rebuilds lingering in the layout.
    plugin_toggle_btns_.clear();
    while (QLayoutItem* item = plugin_bar_layout_->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            // Deferred deletion: rebuildPluginBar() can run inside the
            // clicked button's own toggled() emission (opening an editor
            // rebuilds the bar), and destroying the sender mid-emission
            // crashes. Hide now so no stale button is visible meanwhile.
            if (w == zoom_out_btn_ || w == zoom_default_btn_ || w == zoom_in_btn_) {
                continue; // fixed zoom buttons survive rebuilds (re-added below)
            }
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
    auto* panel_lbl = new QLabel("Panel:", plugin_bar_);
    panel_lbl->setStyleSheet("color: #8B95A5; font-size: 11px;");
    plugin_bar_layout_->addWidget(panel_lbl);
    for (const auto& slot : project_.instruments) {
        if (!engine_.isInstrumentVst3(slot.id)) continue;
        QString label = QString::fromStdString(engine_.instrumentDisplayName(slot.id));
        if (label.isEmpty()) label = QString::fromStdString(slot.name);
        if (label.isEmpty()) label = QString::fromStdString(slot.id);
        auto* btn = new QPushButton(label, plugin_bar_);
        btn->setCheckable(true);
        btn->setToolTip(QString("Panel: %1").arg(label));
        btn->setStyleSheet(
            "QPushButton { background: #2A3038; color: #9AA4B2; border: 1px solid #3A424E; border-radius: 3px; padding: 2px 10px; font-size: 11px; }"
            "QPushButton:checked { background: #2E86DE; color: white; border-color: #2E86DE; }");
        auto eit = vst3_editors_.find(slot.id);
        const bool shown = eit != vst3_editors_.end() && eit->second && eit->second->isVisible();
        btn->setChecked(shown);
        const std::string iid = slot.id;
        connect(btn, &QPushButton::toggled, this, [this, iid](bool on) {
            onPluginPanelToggled(iid, on);
        });
        plugin_bar_layout_->addWidget(btn);
        plugin_toggle_btns_[iid] = btn;
    }
    // FX insert slots (track chains + master chain), keyed "fx:<id>"
    auto addFxButton = [this](const FxSlot& fx) {
        if (!engine_.hasFxInstance(fx.id)) return;
        const std::string key = "fx:" + fx.id;
        QString label = "FX: " + QString::fromStdString(engine_.fxDisplayName(fx.id));
        if (label == "FX: ") label = "FX: " + QString::fromStdString(fx.name);
        auto* btn = new QPushButton(label, plugin_bar_);
        btn->setCheckable(true);
        btn->setToolTip(QString("Panel: %1").arg(label));
        btn->setStyleSheet(
            "QPushButton { background: #2A3038; color: #9AA4B2; border: 1px solid #3A424E; border-radius: 3px; padding: 2px 10px; font-size: 11px; }"
            "QPushButton:checked { background: #2E86DE; color: white; border-color: #2E86DE; }");
        auto eit = vst3_editors_.find(key);
        btn->setChecked(eit != vst3_editors_.end() && eit->second && eit->second->isVisible());
        connect(btn, &QPushButton::toggled, this, [this, key](bool on) {
            onPluginPanelToggled(key, on);
        });
        plugin_bar_layout_->addWidget(btn);
        plugin_toggle_btns_[key] = btn;
    };
    for (const auto& trk : project_.tracks) {
        for (const auto& fx : trk.fx_slots) addFxButton(fx);
    }
    for (const auto& fx : project_.master_bus.fx_slots) addFxButton(fx);
    plugin_bar_layout_->addStretch(1);
    if (zoom_out_btn_) plugin_bar_layout_->addWidget(zoom_out_btn_);
    if (zoom_default_btn_) plugin_bar_layout_->addWidget(zoom_default_btn_);
    if (zoom_in_btn_) plugin_bar_layout_->addWidget(zoom_in_btn_);
}

void MainWindow::applyTimelineZoom(int idx) {
    static constexpr double kFactors[] = {0.25, 0.5, 1.0, 2.0};
    static constexpr int kCount = 4;
    timeline_zoom_idx_ = std::clamp(idx, 0, kCount - 1);
    const double factor = kFactors[timeline_zoom_idx_];
    QScrollBar* hbar = timeline_scroll_ ? timeline_scroll_->horizontalScrollBar() : nullptr;
    const double old_pps = timeline_->pixelsPerSecond();
    const double left_sec = (hbar && old_pps > 0) ? hbar->value() / old_pps : 0.0;
    timeline_->setPixelsPerSecond(120.0 * factor);
    if (hbar) hbar->setValue(static_cast<int>(left_sec * timeline_->pixelsPerSecond()));
    if (zoom_out_btn_) zoom_out_btn_->setEnabled(timeline_zoom_idx_ > 0);
    if (zoom_in_btn_) zoom_in_btn_->setEnabled(timeline_zoom_idx_ < kCount - 1);
    statusBar()->showMessage(
        QStringLiteral("横スケール: ×%1（%2 px/秒）")
            .arg(factor, 0, 'f', 2)
            .arg(static_cast<int>(std::llround(timeline_->pixelsPerSecond()))),
        3000);
}

void MainWindow::onPluginPanelToggled(const std::string& inst_id, bool on) {
    if (inst_id.rfind("fx:", 0) == 0) {
        const std::string fx_id = inst_id.substr(3);
        auto fx_eit = vst3_editors_.find(inst_id);
        if (on) {
            if (fx_eit != vst3_editors_.end() && fx_eit->second) {
                fx_eit->second->show();
                fx_eit->second->raise();
                fx_eit->second->activateWindow();
                return;
            }
            if (!openFxEditor(fx_id)) {
                auto bit = plugin_toggle_btns_.find(inst_id);
                if (bit != plugin_toggle_btns_.end() && bit->second) bit->second->setChecked(false);
            }
        } else {
            if (fx_eit != vst3_editors_.end() && fx_eit->second) fx_eit->second->hide();
        }
        return;
    }
    auto eit = vst3_editors_.find(inst_id);
    if (on) {
        if (eit != vst3_editors_.end() && eit->second) {
            eit->second->show();
            eit->second->raise();
            eit->second->activateWindow();
            return;
        }
        // Open this instrument's editor directly (also works when the
        // slot is an extra instrument on a track, not the primary one)
        if (openInstrumentEditorByInstId(QString::fromStdString(inst_id))) return;
        // Nothing to show: uncheck
        auto bit = plugin_toggle_btns_.find(inst_id);
        if (bit != plugin_toggle_btns_.end() && bit->second) bit->second->setChecked(false);
    } else {
        if (eit != vst3_editors_.end() && eit->second) eit->second->hide();
    }
}

void MainWindow::rebuildTrackListUi() {
    if (apply_inst_combo_) {
        const QString cur = apply_inst_combo_->currentData().toString();
        apply_inst_combo_->blockSignals(true);
        apply_inst_combo_->clear();
        for (const auto& inst : project_.instruments) {
            QString label = QString::fromStdString(inst.name);
            if (inst.type == InstrumentType::Vst3) label = "[VST3] " + label;
            apply_inst_combo_->addItem(label, QString::fromStdString(inst.id));
        }
        const int idx = apply_inst_combo_->findData(cur);
        if (idx >= 0) apply_inst_combo_->setCurrentIndex(idx);
        apply_inst_combo_->blockSignals(false);
    }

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
        connect(row, &TrackRowWidget::selectToggled, this, [this](const QString& id, bool s) {
            if (Track* t = project_.findTrack(id.toStdString())) t->selected = s;
            engine_.setTrackSelected(id.toStdString(), s);
        });
        connect(row, &TrackRowWidget::exclusiveSelectRequested, this, [this](const QString& id) {
            const std::string tid = id.toStdString();
            // Already the only selected track -> clear all selection;
            // otherwise select only this track (and unmute it).
            bool only_this = true;
            for (const auto& t : project_.tracks) {
                if (t.selected && t.id != tid) only_this = false;
            }
            Track* self = project_.findTrack(tid);
            if (only_this && self && self->selected) {
                for (auto& t : project_.tracks) {
                    t.selected = false;
                    engine_.setTrackSelected(t.id, false);
                }
            } else {
                for (auto& t : project_.tracks) {
                    const bool on = (t.id == tid);
                    t.selected = on;
                    engine_.setTrackSelected(t.id, on);
                    if (on && t.mute) {
                        t.mute = false;
                        engine_.setTrackMute(t.id, false);
                    }
                }
            }
            int selected_count = 0;
            for (const auto& t : project_.tracks) if (t.selected) ++selected_count;
            for (TrackRowWidget* r : track_rows_) {
                const Track* t = project_.findTrack(r->trackId());
                if (!t) continue;
                r->setSelectChecked(t->selected);
                r->setSingleChecked(t->selected && selected_count == 1);
                r->setMuteChecked(t->mute);
            }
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
        connect(row, &TrackRowWidget::freezeTrackRequested, this, [this](const QString& id) {
            freezeSingleTrack(id.toStdString());
        });
        connect(row, &TrackRowWidget::openInstrumentByIdRequested, this, [this](const QString& iid) {
            openInstrumentEditorByInstId(iid);
        });
        connect(row, &TrackRowWidget::duplicateTrackRequested, this,
                [this](const QString& id) { duplicateTrack(id.toStdString()); });
        connect(row, &TrackRowWidget::removeTrackRequested, this, [this](const QString& id) {
            std::string sid = id.toStdString();
            project_.tracks.erase(std::remove_if(project_.tracks.begin(), project_.tracks.end(),
                                                 [&](const Track& t) { return t.id == sid; }),
                                  project_.tracks.end());
            reloadEngineAndUi();
        });
        connect(row, &TrackRowWidget::extraInstrumentsChanged, this,
                [this](const QString& id, const QStringList& inst_ids) {
            Track* t = project_.findTrack(id.toStdString());
            if (!t) return;
            t->instrument_ids_extra.clear();
            for (const auto& qid : inst_ids) {
                t->instrument_ids_extra.push_back(qid.toStdString());
            }
            reloadEngineAndUi();
        });
        connect(row, &TrackRowWidget::collapsedToggled, this,
                [this](const QString& id, bool collapsed) {
            Track* t = project_.findTrack(id.toStdString());
            if (!t) return;
            t->collapsed = collapsed;
            reloadEngineAndUi();
        });
        connect(row, &TrackRowWidget::openFxChainRequested, this, [this](const QString& id) {
            openFxChainDialog(id.toStdString());
        });
        connect(row, &TrackRowWidget::trackReorderRequested, this,
                [this](const QString& id, int delta) {
            auto& tracks = project_.tracks;
            int from = -1;
            for (size_t i = 0; i < tracks.size(); ++i) {
                if (tracks[i].id == id.toStdString()) { from = static_cast<int>(i); break; }
            }
            if (from < 0) return;
            int to = std::clamp(from + delta, 0, static_cast<int>(tracks.size()) - 1);
            if (to == from) return;
            Track moving = std::move(tracks[static_cast<size_t>(from)]);
            tracks.erase(tracks.begin() + from);
            tracks.insert(tracks.begin() + to, std::move(moving));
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
    selection_loop_active_ = false;
}

void MainWindow::seekToSample(int64_t sample) {
    engine_.seekSample(std::max<int64_t>(0, sample));
    // Scroll the timeline so the new playhead position is in view (the
    // follow-scroll in onUiTick only runs while playing).
    scrollTimelineToSample(sample);
}

void MainWindow::scrollTimelineToSample(int64_t sample) {
    if (timeline_scroll_ && timeline_ && project_.sample_rate > 0) {
        const double sec = static_cast<double>(std::max<int64_t>(0, sample)) /
                           static_cast<double>(project_.sample_rate);
        const int x = static_cast<int>(std::round(sec * timeline_->pixelsPerSecond()));
        if (QScrollBar* hbar = timeline_scroll_->horizontalScrollBar()) {
            const int view_w = timeline_scroll_->viewport()->width();
            const int target = x - view_w * 15 / 100;
            hbar->setValue(std::clamp(target, hbar->minimum(), hbar->maximum()));
        }
    }
}

void MainWindow::onViewToCursor() {
    scrollTimelineToSample(engine_.playheadSample());
}

void MainWindow::onSeekStart() {
    seekToSample(0);
}

namespace {
// Bar-boundary tick before (next=false) or after (next=true) `tick`.
// Prev from exactly a bar line goes to the previous bar; mid-bar goes to
// the current bar's start. Next always goes to the following bar line.
int64_t barBoundaryTick(const TempoMap& m, int64_t tick, bool next) {
    const int64_t ppqn = std::max<int64_t>(1, m.ppqn);
    static const TimeSignatureEvent kDefault{0, 4, 4, 24, 8};
    const auto& sigs = m.time_signatures.empty()
                           ? std::vector<TimeSignatureEvent>{kDefault}
                           : m.time_signatures;
    int64_t result = 0;
    for (size_t si = 0; si < sigs.size(); ++si) {
        const int64_t seg_start = sigs[si].tick;
        const int64_t seg_end = (si + 1 < sigs.size()) ? sigs[si + 1].tick : INT64_MAX / 4;
        const int64_t den = std::max<int64_t>(1, sigs[si].denominator);
        const int64_t bar_len = std::max<int64_t>(1, ppqn * 4 / den) *
                                std::max<int64_t>(1, sigs[si].numerator);
        for (int64_t bt = seg_start; bt < seg_end; bt += bar_len) {
            if (next) {
                if (bt > tick) return bt;
            } else {
                if (bt < tick) result = bt;
                else break;
            }
        }
    }
    return result;
}
} // namespace

void MainWindow::onSeekPrevBar() {
    if (project_.sample_rate == 0) return;
    const TempoMap cond = engine_.effectiveConductor();
    const double sec = static_cast<double>(engine_.playheadSample()) /
                       static_cast<double>(project_.sample_rate);
    const int64_t tick = cond.secondsToTick(sec);
    seekToSample(cond.tickToSample(barBoundaryTick(cond, tick, false),
                                   project_.sample_rate));
}

void MainWindow::onSeekNextBar() {
    if (project_.sample_rate == 0) return;
    const TempoMap cond = engine_.effectiveConductor();
    const double sec = static_cast<double>(engine_.playheadSample()) /
                       static_cast<double>(project_.sample_rate);
    const int64_t tick = cond.secondsToTick(sec);
    seekToSample(cond.tickToSample(barBoundaryTick(cond, tick, true),
                                   project_.sample_rate));
}

void MainWindow::onSeekEnd() {
    seekToSample(engine_.totalLengthSamples());
}

void MainWindow::onUiTick() {
    // Compensate for output buffering: the engine playhead counts samples handed
    // to the device, which become audible outputLatencyFrames later. Showing
    // the compensated position keeps cursor and actual sound in sync.
    const int64_t pos = engine_.playheadSample();
    // Latency compensation only while playing: when stopped, the reported
    // latency fluctuates and would make the parked cursor shake in place.
    const int64_t latency = engine_.isPlaying()
                                ? static_cast<int64_t>(audio_out_.outputLatencyFrames())
                                : 0;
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

    // Periodically refresh per-track bank/patch labels (MIDI tracks).
    if ((ui_tick_count_ % 10) == 0) {
        for (TrackRowWidget* r : track_rows_) {
            const Track* t = project_.findTrack(r->trackId());
            if (!t || t->kind != TrackKind::Midi) continue;
            r->setBankPatchText(QString::fromStdString(
                engine_.instrumentChannelLabel(t->instrument_id, t->midi_channel)));
        }
    }

    const int64_t pos_for_time = disp_pos;
    double sec = (project_.sample_rate > 0) ? static_cast<double>(pos_for_time) / project_.sample_rate : 0.0;
    int64_t cur_tick = engine_.effectiveConductor().secondsToTick(sec);
    for (auto& kv : midi_editors_) {
        if (kv.second) kv.second->setPlayheadTick(cur_tick);
    }
    for (auto& kv : wave_editors_) {
        if (kv.second) {
            // Editor map keys are "track_id#clip_idx"
            const std::string key = kv.first;
            const size_t hash = key.rfind('#');
            const std::string tid = (hash == std::string::npos) ? key : key.substr(0, hash);
            int cidx = 0;
            if (hash != std::string::npos) {
                try { cidx = std::stoi(key.substr(hash + 1)); } catch (...) { cidx = 0; }
            }
            int64_t offset = 0;
            if (const Track* t = project_.findTrack(tid)) {
                if (cidx >= 0 && cidx < static_cast<int>(t->clips.size())) {
                    const AudioClip& clip = t->clips[static_cast<size_t>(cidx)];
                    offset = clip.start_sample - clip.trim_start_sample;
                }
            }
            kv.second->setPlayheadFrame(disp_pos - offset);
        }
    }

    int mins = static_cast<int>(sec) / 60;
    double rem = sec - mins * 60.0;
    {
        QString t = QString("%1:%2  |  %3 smp")
                        .arg(mins, 2, 10, QChar('0'))
                        .arg(rem, 6, 'f', 3, QChar('0'))
                        .arg(disp_pos);
        if (t != last_time_text_) {
            last_time_text_ = t;
            time_label_->setText(t);
        }
    }

    // Cursor position readout: bar.beat.tick (from the display tick)
    {
        const TempoMap cond = engine_.effectiveConductor();
        std::vector<TimeSignatureEvent> sigs = cond.time_signatures;
        if (sigs.empty() || sigs.front().tick > 0)
            sigs.insert(sigs.begin(), TimeSignatureEvent{0, 4, 4, 24, 8});
        int64_t bar_num = 1;
        int64_t bar_start = 0;
        int64_t beat = 1;
        int64_t tick_in_beat = 0;
        bool found = false;
        for (size_t i = 0; i < sigs.size() && !found; ++i) {
            const int64_t seg_end = (i + 1 < sigs.size()) ? sigs[i + 1].tick : INT64_MAX;
            const int64_t beat_len =
                std::max<int64_t>(1, static_cast<int64_t>(cond.ppqn) * 4 / std::max<uint8_t>(sigs[i].denominator, 1));
            const int64_t bar_len = beat_len * std::max<uint8_t>(sigs[i].numerator, 1);
            while (bar_start + bar_len <= cur_tick && bar_start + bar_len <= seg_end) {
                bar_start += bar_len;
                ++bar_num;
            }
            if (cur_tick < seg_end) {
                const int64_t in_bar = cur_tick - bar_start;
                beat = in_bar / beat_len + 1;
                tick_in_beat = in_bar % beat_len;
                found = true;
            }
        }
        if (!found) { beat = 1; tick_in_beat = 0; }
        const QString p = QString("%1.%2.%3")
                              .arg(bar_num)
                              .arg(beat)
                              .arg(tick_in_beat, 3, 10, QChar('0'));
        if (p != pos_label_->text()) pos_label_->setText(p);
    }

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
