#include "ui/fx_chain_dialog.hpp"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

namespace ethdaw {

FxChainDialog::FxChainDialog(const QString& title,
                             std::vector<FxSlot> chain,
                             std::vector<Vst3PluginInfo> availableFx,
                             QWidget* parent)
    : QDialog(parent), chain_(std::move(chain)), available_(std::move(availableFx)) {
    setWindowTitle(title);
    setModal(true);
    resize(520, 420);

    auto* lay = new QVBoxLayout(this);

    lay->addWidget(new QLabel("FXチェーン（上から順に処理、チェックで有効/無効）", this));
    chain_list_ = new QListWidget(this);
    lay->addWidget(chain_list_, 1);

    auto* row = new QHBoxLayout();
    auto* up_btn = new QPushButton("▲ 上へ", this);
    auto* down_btn = new QPushButton("▼ 下へ", this);
    auto* edit_btn = new QPushButton("エディタを開く", this);
    auto* remove_btn = new QPushButton("削除", this);
    row->addWidget(up_btn);
    row->addWidget(down_btn);
    row->addWidget(edit_btn);
    row->addWidget(remove_btn);
    lay->addLayout(row);

    lay->addWidget(new QLabel("利用可能なFXプラグイン（システムVST3）", this));
    avail_list_ = new QListWidget(this);
    for (const auto& pi : available_) {
        QString text = QString::fromStdString(pi.name);
        if (!pi.vendor.empty()) text += "  (" + QString::fromStdString(pi.vendor) + ")";
        avail_list_->addItem(text);
    }
    lay->addWidget(avail_list_, 1);

    auto* add_btn = new QPushButton("選択したFXを追加", this);
    lay->addWidget(add_btn);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    lay->addWidget(buttons);

    rebuildChainList();

    connect(add_btn, &QPushButton::clicked, this, [this]() {
        const int idx = avail_list_->currentRow();
        if (idx < 0 || idx >= static_cast<int>(available_.size())) return;
        const auto& pi = available_[static_cast<size_t>(idx)];
        FxSlot fx;
        fx.id = ""; // assigned by the caller on accept
        fx.name = pi.name;
        fx.plugin_path = pi.bundle_path;
        fx.class_id = pi.class_id;
        fx.enabled = true;
        chain_.push_back(std::move(fx));
        rebuildChainList();
        chain_list_->setCurrentRow(static_cast<int>(chain_.size()) - 1);
    });
    connect(remove_btn, &QPushButton::clicked, this, [this]() {
        const int idx = chain_list_->currentRow();
        if (idx < 0 || idx >= static_cast<int>(chain_.size())) return;
        chain_.erase(chain_.begin() + idx);
        rebuildChainList();
    });
    connect(up_btn, &QPushButton::clicked, this, [this]() { moveCurrent(-1); });
    connect(down_btn, &QPushButton::clicked, this, [this]() { moveCurrent(1); });
    connect(edit_btn, &QPushButton::clicked, this, [this]() {
        const int idx = chain_list_->currentRow();
        if (idx < 0 || idx >= static_cast<int>(chain_.size())) return;
        const std::string& id = chain_[static_cast<size_t>(idx)].id;
        syncEnabledFromList();
        if (id.empty()) {
            // Newly added slot: not in the engine yet. Close as accepted
            // so the caller applies the chain, then opens this editor.
            pending_editor_index_ = idx;
            accept();
            return;
        }
        if (editor_cb_) editor_cb_(id);
    });
    connect(buttons, &QDialogButtonBox::accepted, this, [this]() {
        syncEnabledFromList();
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

void FxChainDialog::rebuildChainList() {
    chain_list_->clear();
    for (const auto& fx : chain_) {
        auto* item = new QListWidgetItem(QString::fromStdString(fx.name.empty() ? fx.id : fx.name));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(fx.enabled ? Qt::Checked : Qt::Unchecked);
        chain_list_->addItem(item);
    }
}

void FxChainDialog::syncEnabledFromList() {
    for (size_t i = 0; i < chain_.size() && i < static_cast<size_t>(chain_list_->count()); ++i) {
        chain_[i].enabled = chain_list_->item(static_cast<int>(i))->checkState() == Qt::Checked;
    }
}

void FxChainDialog::moveCurrent(int delta) {
    const int idx = chain_list_->currentRow();
    const int target = idx + delta;
    if (idx < 0 || target < 0 || target >= static_cast<int>(chain_.size())) return;
    syncEnabledFromList();
    std::swap(chain_[static_cast<size_t>(idx)], chain_[static_cast<size_t>(target)]);
    rebuildChainList();
    chain_list_->setCurrentRow(target);
}

} // namespace ethdaw
