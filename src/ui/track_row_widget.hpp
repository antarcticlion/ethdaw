#pragma once

#include "core/project.hpp"
#include "ui/meter_widget.hpp"

#include <QWidget>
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

    TrackRowWidget(const Track& track,
                   const std::vector<InstrumentSlot>& instruments,
                   QWidget* parent = nullptr);

    std::string trackId() const { return track_id_; }
    MeterWidget* meter() const { return meter_; }
    void setSoloChecked(bool on);
    void setMuteChecked(bool on);

signals:
    void volumeChanged(const QString& track_id, float db);
    void panChanged(const QString& track_id, float pan_x, float pan_y);
    void muteToggled(const QString& track_id, bool muted);
    void soloToggled(const QString& track_id, bool soloed);
    void exclusiveSoloRequested(const QString& track_id);
    void midiChannelChanged(const QString& track_id, int channel);
    void instrumentChanged(const QString& track_id, const QString& inst_id);
    void openEditorRequested(const QString& track_id, const QString& editor_kind);
    void openInstrumentRequested(const QString& track_id);
    void removeTrackRequested(const QString& track_id);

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
    QPushButton* solo_btn_ = nullptr;
};

} // namespace ethdaw
