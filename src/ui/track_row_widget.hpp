#pragma once

#include "core/project.hpp"
#include "ui/meter_widget.hpp"

#include <QWidget>
#include <QVBoxLayout>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <vector>

namespace ethdaw {

// One row in the MIX Track View (supports both MIDI 1CH+1Instrument and Audio 1-File N-ch)
class TrackRowWidget : public QWidget {
    Q_OBJECT
public:
    static constexpr int kRowHeight = 84;
    static constexpr int kCollapsedRowHeight = 28;

    TrackRowWidget(const Track& track,
                   const std::vector<InstrumentSlot>& instruments,
                   QWidget* parent = nullptr);

    std::string trackId() const { return track_id_; }
    MeterWidget* meter() const { return meter_; }
    void setSelectChecked(bool on);
    void setSingleChecked(bool on);
    void setBankPatchText(const QString& text);
    void setMuteChecked(bool on);
    void setFxCount(int n);
    bool collapsed() const { return collapsed_; }
    void setCollapsed(bool on);

signals:
    void volumeChanged(const QString& track_id, float db);
    void panChanged(const QString& track_id, float pan_x, float pan_y);
    void muteToggled(const QString& track_id, bool muted);
    void selectToggled(const QString& track_id, bool selected);
    void exclusiveSelectRequested(const QString& track_id);
    void midiChannelChanged(const QString& track_id, int channel);
    void instrumentChanged(const QString& track_id, const QString& inst_id);
    void openEditorRequested(const QString& track_id, const QString& editor_kind);
    void openInstrumentRequested(const QString& track_id);
    void openInstrumentByIdRequested(const QString& inst_id);
    void removeTrackRequested(const QString& track_id);
    void duplicateTrackRequested(const QString& track_id);
    void extraInstrumentsChanged(const QString& track_id, const QStringList& inst_ids);
    void openFxChainRequested(const QString& track_id);
    void freezeTrackRequested(const QString& track_id);
    void trackReorderRequested(const QString& track_id, int delta_rows);
    void collapsedToggled(const QString& track_id, bool collapsed);

protected:
    void contextMenuEvent(QContextMenuEvent* event) override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    std::string track_id_;
    MeterWidget* meter_ = nullptr;
    QLabel* vol_label_ = nullptr;
    QSlider* vol_slider_ = nullptr;
    QSlider* pan_x_slider_ = nullptr;
    QSlider* pan_y_slider_ = nullptr;
    QPushButton* mute_btn_ = nullptr;
    QPushButton* select_btn_ = nullptr;
    QPushButton* single_btn_ = nullptr;
    QLabel* bank_patch_label_ = nullptr;
    QString bank_patch_cache_;
    QPushButton* fx_btn_ = nullptr;
    QWidget* color_bar_ = nullptr;
    QLabel* badge_ = nullptr;
    QPushButton* del_btn_ = nullptr;
    QLabel* ch_label_ = nullptr;
    QHBoxLayout* r2_layout_ = nullptr;
    QHBoxLayout* r3_layout_ = nullptr;
    QWidget* extra_host_ = nullptr;
    bool collapsed_ = false;
    QVBoxLayout* extra_layout_ = nullptr;
    std::vector<QComboBox*> extra_combos_;
    std::vector<InstrumentSlot> instruments_;
    std::string primary_inst_id_;
    int drag_press_global_y_ = -1;

    void addExtraInstrumentRow(const QString& selected_id);
    void refreshExtraHeight();
    void emitExtraInstrumentsChanged();
};

} // namespace ethdaw
