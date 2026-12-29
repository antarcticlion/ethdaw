#pragma once

#include "core/project.hpp"
#include "vst3/vst3_scanner.hpp"

#include <QDialog>
#include <functional>
#include <string>
#include <vector>

class QListWidget;
class QListWidgetItem;

namespace ethdaw {

// Modal editor for one FX insert chain (a track's chain or the master chain).
// New slots are returned with an empty id; the caller assigns ids/state files.
class FxChainDialog : public QDialog {
    Q_OBJECT
public:
    FxChainDialog(const QString& title,
                  std::vector<FxSlot> chain,
                  std::vector<Vst3PluginInfo> availableFx,
                  QWidget* parent = nullptr);

    std::vector<FxSlot> chain() const { return chain_; }
    // Index of the slot whose editor was requested while newly added
    // (id not yet assigned / not yet in engine); the caller applies the
    // chain on accept and then opens that slot's editor.
    int pendingEditorIndex() const { return pending_editor_index_; }
    void setEditorCallback(std::function<void(const std::string& fx_id)> cb) {
        editor_cb_ = std::move(cb);
    }

private:
    void rebuildChainList();
    void syncEnabledFromList();
    void moveCurrent(int delta);

    std::vector<FxSlot> chain_;
    std::vector<Vst3PluginInfo> available_;
    std::function<void(const std::string&)> editor_cb_;
    int pending_editor_index_ = -1;

    QListWidget* chain_list_ = nullptr;
    QListWidget* avail_list_ = nullptr;
};

} // namespace ethdaw
