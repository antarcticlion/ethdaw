#pragma once

#include "ui/wave_editor_widget.hpp"
#include "ui/wave_session.hpp"

#include <QMainWindow>
#include <QAction>
#include <QLabel>

namespace ethdaw {

class WaveEditorWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit WaveEditorWindow(WaveEditSession* session, QWidget* parent = nullptr);

    WaveEditSession* session() const { return session_; }
    WaveEditorWidget* waveWidget() const { return wave_widget_; }

    void setPlayheadFrame(int64_t local_frame);

signals:
    void audioSaved(const QString& track_id, int clip_idx, const QString& audio_path);
    void playRequested();
    void playRangeRequested(qint64 startFrame, qint64 endFrame, bool hasSelection);
    void pauseRequested();
    void stopRequested();

private slots:
    void onSaveAsset();
    void onSaveAssetAs();
    void onDirtyChanged(bool dirty);
    void refreshStatus();

private:
    WaveEditSession* session_ = nullptr;
    WaveEditorWidget* wave_widget_ = nullptr;
    QAction* undo_act_ = nullptr;
    QAction* redo_act_ = nullptr;
    QLabel* info_lbl_ = nullptr;

    void updateTitle();
};

} // namespace ethdaw
