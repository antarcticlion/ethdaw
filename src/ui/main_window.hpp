#pragma once

#include "core/project.hpp"
#include "engine/audio_output.hpp"
#include "engine/midi_input.hpp"
#include "engine/mixer_engine.hpp"
#include "ui/meter_widget.hpp"
#include "ui/midi_editor_window.hpp"
#include "ui/midi_session.hpp"
#include "ui/timeline_widget.hpp"
#include "ui/track_row_widget.hpp"
#include "ui/wave_editor_window.hpp"
#include "ui/virtual_keyboard_widget.hpp"
#include "ui/vst3_editor_window.hpp"
#include "ui/vst3_param_dialog.hpp"
#include "ui/wave_session.hpp"
#include "vst3/vst3_scanner.hpp"

#include <QAction>
#include <QMainWindow>
#include <QComboBox>
#include <QList>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>
#include <string>
#include <unordered_map>
#include <vector>

class QMenu;
class QProgressBar;

namespace ethdaw {

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    bool openProjectFile(const QString& ethdaw_path);
    bool createDemoProject(const QString& dir_path, ChannelLayout layout = ChannelLayout::Surround51);
    MidiEditorWindow* openMidiEditor(const QString& track_id);
    WaveEditorWindow* openWaveEditor(const QString& track_id, int clip_idx = 0);
    // Native VST3 GUI priority with automatic Vst3ParamDialog fallback
    QWidget* openInstrumentEditor(const QString& track_id);
    QWidget* openInstrumentEditorByInstId(const QString& inst_id);
    void openFxChainDialog(const std::string& track_id); // empty = master bus
    Vst3EditorWindow* openFxEditor(const std::string& fx_id);
    const FxSlot* findFxSlot(const std::string& fx_id) const;
    Vst3EditorWindow* openVst3NativeEditor(const QString& track_id);
    Vst3EditorWindow* openVst3NativeEditorByInstId(const QString& inst_id);
    Vst3ParamDialog* openInstrumentDialog(const QString& track_id);
    Vst3ParamDialog* openInstrumentDialogByInstId(const QString& inst_id);
    VirtualKeyboardWidget* virtualKeyboard() const { return virtual_keyboard_; }
    void setVirtualKeyboardVisible(bool visible);

private slots:
    void onNewProject();
    void onOpenProject();
    void onOpenSmfAsProject();
    void onImportSmfTracks();
    bool importSmfIntoProject(const QString& smf_path, bool append);
    void onSaveProject();
    void onSaveProjectAs();
    void onCreateDemoDialog();
    void onExportAudio();
    void onExportSpectrogramVideo();

    void onAddMidiTrack();
    void onFreezeMidiTracks();
    void onFreezeSelectedTracks();
    void freezeTracks(const std::vector<std::pair<std::string, std::string>>& targets,
                      const QString& confirm_title);
    void freezeSingleTrack(const std::string& track_id);
    void applyInstrumentToAllMidiTracks();
    void onAddAudioTrack();
    void onLoadVst3Plugin();
    void onScanVst3Directory();
    void onScanVst3DefaultPaths();
    void onSaveAllVst3States();
    void onMasterLayoutChanged(int index);

    void onPlay();
    void onPause();
    void onStop();
    void onLoopToggled(bool on);
    void onSeekStart();
    void onSeekPrevBar();
    void onSeekNextBar();
    void onSeekEnd();
    void onViewToCursor();
    void seekToSample(int64_t sample);
    void scrollTimelineToSample(int64_t sample);
    void onUiTick();

private:
    // Status-bar load progress (project/SMF loading)
    QProgressBar* load_progress_ = nullptr;
    void setLoadProgress(int percent, const QString& text);
    void clearLoadProgress();

    void ensureVst3StateFiles();
    void duplicateTrack(const std::string& track_id);
    void showLaneContextMenu(int lane_idx, int clip_idx,
                             const QPoint& global_pos, int64_t timeline_sample);

    // Recently used files (File menu bottom, persisted via QSettings)
    void addToRecentFiles(const QString& path);
    void rebuildRecentFileMenu();
    void openRecentFile(const QString& path);

    Project project_;
    std::string current_project_path_;
    QMenu* file_menu_ = nullptr;
    QList<QAction*> recent_menu_actions_;

    // Waveform clip clipboard (timeline lane context menu)
    AudioClip clipboard_clip_;
    bool has_clipboard_clip_ = false;
    void splitClipAt(const std::string& track_id, int clip_idx, int64_t timeline_sample);
    void trimClipSilence(const std::string& track_id, int clip_idx);
    void duplicateClip(const std::string& track_id, int clip_idx);
    void deleteClip(const std::string& track_id, int clip_idx);
    void pasteClipAt(int lane_idx, int64_t timeline_sample);
    void pasteClipAsNewTrack(int lane_idx, int64_t timeline_sample);
    MixerEngine engine_;
    AudioOutputDevice audio_out_;
    MidiInputManager midi_in_;

    // Transport widgets
    QPushButton* seek_start_btn_ = nullptr;
    QPushButton* seek_prev_bar_btn_ = nullptr;
    QPushButton* seek_next_bar_btn_ = nullptr;
    QPushButton* seek_end_btn_ = nullptr;
    QPushButton* play_btn_ = nullptr;
    QPushButton* pause_btn_ = nullptr;
    QPushButton* stop_btn_ = nullptr;
    QPushButton* loop_btn_ = nullptr;
    bool selection_loop_active_ = false;
    QLabel* time_label_ = nullptr;
    QLabel* pos_label_ = nullptr;
    QPushButton* view_cursor_btn_ = nullptr;
    QLabel* backend_label_ = nullptr;
    QComboBox* master_layout_combo_ = nullptr;

    // MIX Track View (left) & Timeline (center) & Master Strip (right)
    QScrollArea* track_scroll_ = nullptr;
    QWidget* track_list_container_ = nullptr;
    QVBoxLayout* track_list_layout_ = nullptr;
    std::vector<TrackRowWidget*> track_rows_;
    QComboBox* apply_inst_combo_ = nullptr;

    QScrollArea* timeline_scroll_ = nullptr;
    TimelineWidget* timeline_ = nullptr;

    MeterWidget* master_meter_ = nullptr;
    QSlider* master_vol_slider_ = nullptr;
    QLabel* master_vol_label_ = nullptr;

    // Open MIDI Edit Sessions & Editor Windows (1 per MIDI track)
    std::unordered_map<std::string, MidiEditSession*> midi_sessions_;
    std::unordered_map<std::string, MidiEditorWindow*> midi_editors_;

    // Open Wave Edit Sessions & Editor Windows (1 per Audio track)
    std::unordered_map<std::string, WaveEditSession*> wave_sessions_;
    std::unordered_map<std::string, WaveEditorWindow*> wave_editors_;

    // Open Native VST3 GUI Windows (1 per InstrumentSlot)
    std::unordered_map<std::string, Vst3EditorWindow*> vst3_editors_;

    // Plugin panel visibility bar (between toolbar and track view):
    // one checkable button per loaded VST3 instrument slot.
    QWidget* plugin_bar_ = nullptr;
    QHBoxLayout* plugin_bar_layout_ = nullptr;
    std::unordered_map<std::string, QPushButton*> plugin_toggle_btns_;
    // Fixed horizontal-zoom buttons at the right end of the plugin bar
    QPushButton* zoom_out_btn_ = nullptr;
    QPushButton* zoom_default_btn_ = nullptr;
    QPushButton* zoom_in_btn_ = nullptr;
    int timeline_zoom_idx_ = 2; // factors: 0.25 / 0.5 / 1.0 (default) / 2.0
    void applyTimelineZoom(int idx);
    void rebuildPluginBar();
    void onPluginPanelToggled(const std::string& inst_id, bool on);

    // Bottom Virtual Keyboard & Hardware MIDI Input dock bar
    VirtualKeyboardWidget* virtual_keyboard_ = nullptr;
    QAction* toggle_kbd_act_ = nullptr;

    QTimer* ui_timer_ = nullptr;
    int ui_tick_count_ = 0;
    QString last_time_text_;

    void setupMenus();
    void setupTransportBar();
    void setupCentralWorkspace();
    void closeAllEditors();
    void reloadEngineAndUi();
    void rebuildTrackListUi();
    void startAudioDeviceIfNeeded();
    void updateWindowTitle();
    int registerVst3Plugins(const std::vector<Vst3PluginInfo>& found);
    void refreshMidiInputPorts();
};

} // namespace ethdaw
