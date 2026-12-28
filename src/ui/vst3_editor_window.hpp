#pragma once

#include "core/project.hpp"
#include "engine/mixer_engine.hpp"
#include "vst3/vst3_abi.hpp"

#include <QMainWindow>
#include <QLabel>
#include <QResizeEvent>
#include <QCloseEvent>
#include <cstdint>
#include <string>

namespace ethdaw {

class Vst3HostPlugFrame;

// Native VST3 Plugin GUI container window embedding IPlugView via:
//   - Linux/WSL2: X11EmbedWindowID + IPlugFrame + Linux::IRunLoop (QTimer + QSocketNotifier)
//   - Windows:    HWND + IPlugFrame
class Vst3EditorWindow : public QMainWindow {
    Q_OBJECT
public:
    Vst3EditorWindow(MixerEngine* engine,
                     const InstrumentSlot& slot,
                     const std::string& resolved_state_path,
                     QWidget* parent = nullptr);
    ~Vst3EditorWindow() override;

    // Attach the plugin's IPlugView into the native container widget.
    // Returns false if the plugin has no native view or does not support the host platform type.
    bool attachView(vst3::IPlugView* view);
    void detachView();

    bool isAttached() const { return attached_; }
    const std::string& instrumentId() const { return slot_.id; }
    QSize embeddedViewSize() const;

    // Host-driven container resize helper (respects plugin checkSizeConstraint)
    void requestContainerResize(int width, int height);

    // Diagnostics for Step 7 verification tests
    int activeTimerCount() const;
    int activeFdHandlerCount() const;
    uint64_t timerCallbackCount() const;
    uint64_t fdCallbackCount() const;

signals:
    void openGenericParamsRequested(const QString& inst_id);
    void stateSaved(const QString& inst_id, const QString& state_path);
    void stateLoaded(const QString& inst_id, const QString& state_path);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onSaveState();
    void onLoadState();

private:
    friend class Vst3HostPlugFrame;

    MixerEngine* engine_ = nullptr;
    InstrumentSlot slot_;
    std::string resolved_state_path_;

    QWidget* container_ = nullptr;
    QLabel* size_label_ = nullptr;

    vst3::IPlugView* view_ = nullptr;
    Vst3HostPlugFrame* plug_frame_ = nullptr;
    bool attached_ = false;
    bool resizing_guard_ = false;
    int top_bar_height_ = 34;

    void handlePluginResizeRequest(int width, int height);
    void updateSizeLabel(int w, int h);
};

} // namespace ethdaw
