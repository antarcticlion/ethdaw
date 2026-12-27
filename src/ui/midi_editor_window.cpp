#include "ui/midi_editor_window.hpp"
#include "core/app_info.hpp"

#include <QFileDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QToolBar>

namespace ethdaw {

MidiEditorWindow::MidiEditorWindow(MidiEditSession* session, QWidget* parent)
    : QMainWindow(parent), session_(session) {
    resize(1240, 740);

    auto* tb = addToolBar("MIDI Tools");
    tb->setMovable(false);
    tb->setStyleSheet(
        "QToolBar { background: #202328; border-bottom: 1px solid #3A3F4B; spacing: 5px; padding: 4px 6px; }"
        "QPushButton, QToolButton { background: #343A44; color: #E8ECF2; border: 1px solid #4A5260; border-radius: 3px; padding: 3px 7px; font-size: 11px; }"
        "QPushButton:hover, QToolButton:hover { background: #434B58; }"
        "QComboBox { background: #1E2126; color: #E8ECF2; border: 1px solid #454C59; border-radius: 3px; padding: 2px 5px; font-size: 11px; }"
    );

    undo_act_ = session_->undoStack()->createUndoAction(this, "Undo");
    undo_act_->setShortcut(QKeySequence::Undo);
    redo_act_ = session_->undoStack()->createRedoAction(this, "Redo");
    redo_act_->setShortcut(QKeySequence::Redo);
    tb->addAction(undo_act_);
    tb->addAction(redo_act_);
    tb->addSeparator();

    // Tool selector (syncs both Piano Roll and Score)
    auto* tool_combo = new QComboBox(this);
    tool_combo->addItem("Select / Move", 0);
    tool_combo->addItem("Draw Note",     1);
    tb->addWidget(new QLabel(" Tool:", this));
    tb->addWidget(tool_combo);

    // Snap selector
    auto* snap_combo = new QComboBox(this);
    snap_combo->addItem("1/4",  4);
    snap_combo->addItem("1/8",  8);
    snap_combo->addItem("1/16", 16);
    snap_combo->addItem("1/32", 32);
    snap_combo->addItem("Free", 0);
    snap_combo->setCurrentIndex(2); // 1/16
    tb->addWidget(new QLabel(" Snap:", this));
    tb->addWidget(snap_combo);

    // Score Clef selector
    auto* clef_combo = new QComboBox(this);
    clef_combo->addItem("Grand",  static_cast<int>(ScoreWidget::ClefMode::Grand));
    clef_combo->addItem("Treble", static_cast<int>(ScoreWidget::ClefMode::Treble));
    clef_combo->addItem("Bass",   static_cast<int>(ScoreWidget::ClefMode::Bass));
    tb->addWidget(new QLabel(" Clef:", this));
    tb->addWidget(clef_combo);

    auto* zoom_out = new QPushButton("-", this);
    zoom_out->setFixedWidth(24);
    auto* zoom_in  = new QPushButton("+", this);
    zoom_in->setFixedWidth(24);
    tb->addWidget(zoom_out);
    tb->addWidget(zoom_in);
    tb->addSeparator();

    // 3-View Layout Selector
    auto* layout_combo = new QComboBox(this);
    layout_combo->addItem("3-View: Roll + Score + List", 0);
    layout_combo->addItem("Roll + Score",                1);
    layout_combo->addItem("Roll + Event List",           2);
    layout_combo->addItem("Score + Event List",          3);
    layout_combo->addItem("Piano Roll Only",             4);
    layout_combo->addItem("Score Only",                  5);
    layout_combo->addItem("Event List Only",             6);
    tb->addWidget(new QLabel(" View:", this));
    tb->addWidget(layout_combo);
    tb->addSeparator();

    auto* save_smf_btn = new QPushButton("Save SMF", this);
    save_smf_btn->setStyleSheet(
        "QPushButton { background: #2C5E9E; color: white; font-weight: bold; border: 1px solid #4A82C8; "
        "border-radius: 3px; padding: 3px 9px; }"
        "QPushButton:hover { background: #3A72B8; }"
    );
    tb->addWidget(save_smf_btn);

    // Central 3-View synchronized workspace
    main_splitter_ = new QSplitter(Qt::Horizontal, this);
    left_splitter_ = new QSplitter(Qt::Vertical, main_splitter_);

    piano_roll_ = new PianoRollWidget(session_, left_splitter_);
    score_view_ = new ScoreWidget(session_, left_splitter_);
    left_splitter_->addWidget(piano_roll_);
    left_splitter_->addWidget(score_view_);
    left_splitter_->setStretchFactor(0, 3);
    left_splitter_->setStretchFactor(1, 2);
    left_splitter_->setSizes({400, 260});

    event_list_ = new EventListWidget(session_, main_splitter_);
    main_splitter_->addWidget(left_splitter_);
    main_splitter_->addWidget(event_list_);
    main_splitter_->setStretchFactor(0, 3);
    main_splitter_->setStretchFactor(1, 2);
    main_splitter_->setSizes({740, 500});
    setCentralWidget(main_splitter_);

    info_lbl_ = new QLabel(this);
    info_lbl_->setStyleSheet("color: #9AA4B2; font-size: 11px;");
    statusBar()->addPermanentWidget(info_lbl_);

    auto refreshStatus = [this]() {
        const auto& doc = session_->document();
        info_lbl_->setText(QString("CH %1 | Notes: %2 | Events: %3 | PPQN: %4")
                               .arg(doc.channel)
                               .arg(doc.notes.size())
                               .arg(doc.events.size())
                               .arg(doc.ppqn));
    };
    refreshStatus();

    // Cross-view note selection sync between Piano Roll and Score
    connect(piano_roll_, &PianoRollWidget::noteSelectionChanged,
            score_view_, &ScoreWidget::setSelectedNoteIndex);
    connect(score_view_, &ScoreWidget::noteSelectionChanged, this, [this](int) {
        piano_roll_->update();
    });

    connect(session_, &MidiEditSession::documentChanged, this, refreshStatus);
    connect(session_, &MidiEditSession::dirtyChanged, this, &MidiEditorWindow::onDirtyChanged);
    connect(tool_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        bool draw = (idx == 1);
        piano_roll_->setTool(draw ? PianoRollWidget::Tool::Draw : PianoRollWidget::Tool::Select);
        score_view_->setTool(draw ? ScoreWidget::Tool::Draw : ScoreWidget::Tool::Select);
    });
    connect(snap_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, snap_combo](int idx) {
        int div = snap_combo->itemData(idx).toInt();
        piano_roll_->setSnapDivisor(div);
        score_view_->setSnapDivisor(div);
        if (div > 0) score_view_->setNoteValueDivisor(std::min(16, div));
    });
    connect(clef_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, clef_combo](int idx) {
        score_view_->setClefMode(static_cast<ScoreWidget::ClefMode>(clef_combo->itemData(idx).toInt()));
    });
    connect(zoom_out, &QPushButton::clicked, this, [this]() {
        piano_roll_->setPixelsPerBeat(piano_roll_->pixelsPerBeat() * 0.8);
        score_view_->setPixelsPerBeat(score_view_->pixelsPerBeat() * 0.8);
    });
    connect(zoom_in, &QPushButton::clicked, this, [this]() {
        piano_roll_->setPixelsPerBeat(piano_roll_->pixelsPerBeat() * 1.25);
        score_view_->setPixelsPerBeat(score_view_->pixelsPerBeat() * 1.25);
    });
    connect(layout_combo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MidiEditorWindow::onLayoutModeChanged);
    connect(save_smf_btn, &QPushButton::clicked, this, &MidiEditorWindow::onSaveSmf);

    updateTitle();
}

void MidiEditorWindow::setPlayheadTick(int64_t tick) {
    if (piano_roll_) piano_roll_->setPlayheadTick(tick);
    if (score_view_) score_view_->setPlayheadTick(tick);
}

void MidiEditorWindow::onLayoutModeChanged(int index) {
    bool show_roll  = (index == 0 || index == 1 || index == 2 || index == 4);
    bool show_score = (index == 0 || index == 1 || index == 3 || index == 5);
    bool show_list  = (index == 0 || index == 2 || index == 3 || index == 6);

    piano_roll_->setVisible(show_roll);
    score_view_->setVisible(show_score);
    left_splitter_->setVisible(show_roll || show_score);
    event_list_->setVisible(show_list);
}

void MidiEditorWindow::onSaveSmf() {
    std::string target = session_->smfPath();
    if (target.empty()) {
        QString p = QFileDialog::getSaveFileName(this, "Save Standard MIDI File", "track.mid", "MIDI (*.mid)");
        if (p.isEmpty()) return;
        if (!p.endsWith(".mid", Qt::CaseInsensitive)) p += ".mid";
        target = p.toStdString();
    }

    Result r = session_->saveToSmf(target);
    if (!r) {
        QMessageBox::critical(this, "SMF Save Failed", QString::fromStdString(r.error));
    } else {
        statusBar()->showMessage("Saved channel to SMF: " + QString::fromStdString(target), 3500);
        emit smfSaved(QString::fromStdString(session_->trackId()), QString::fromStdString(target));
    }
}

void MidiEditorWindow::onDirtyChanged(bool) {
    updateTitle();
}

void MidiEditorWindow::updateTitle() {
    QString t = QString::fromUtf8(kAppDisplayName)
                + " — MIDI Editor (3-View): "
                + QString::fromStdString(session_->trackName())
                + QString(" (CH%1)").arg(session_->document().channel);
    if (session_->isDirty()) t += " *";
    setWindowTitle(t);
}

} // namespace ethdaw
