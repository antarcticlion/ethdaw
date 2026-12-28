#include "core/app_info.hpp"
#include "ui/main_window.hpp"

#include <QApplication>
#include <QIcon>
#include <QPalette>
#include <QPixmap>
#include <QStyleFactory>
#include <QTimer>
#include <QScrollBar>
#include <QScrollArea>
#include <iostream>
#include <string>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName(QString::fromUtf8(ethdaw::kAppDisplayName));
    app.setApplicationVersion(ethdaw::kAppVersion);
    app.setStyle(QStyleFactory::create("Fusion"));
    {
        QIcon app_icon;
        for (int sz : {16, 32, 48, 64, 128, 256, 512}) {
            app_icon.addPixmap(QPixmap(QStringLiteral(":/icons/ethdaw_%1.png").arg(sz)),
                               QIcon::Normal, QIcon::Off);
        }
        app.setWindowIcon(app_icon);
    }

    QPalette pal;
    pal.setColor(QPalette::Window, QColor(34, 38, 44));
    pal.setColor(QPalette::WindowText, QColor(226, 230, 238));
    pal.setColor(QPalette::Base, QColor(26, 29, 34));
    pal.setColor(QPalette::AlternateBase, QColor(38, 42, 48));
    pal.setColor(QPalette::Text, QColor(226, 230, 238));
    pal.setColor(QPalette::Button, QColor(48, 53, 62));
    pal.setColor(QPalette::ButtonText, QColor(226, 230, 238));
    pal.setColor(QPalette::Highlight, QColor(74, 144, 226));
    pal.setColor(QPalette::HighlightedText, Qt::white);
    app.setPalette(pal);

    ethdaw::MainWindow win;

    QString proj_to_open;
    QString screenshot_out;
    QString midi_track_id;
    QString midi_screenshot_out;
    QString wave_track_id;
    QString wave_screenshot_out;
    QString vst_track_id;
    QString vst_screenshot_out;
    QStringList vst_native_track_ids;
    QString vst_native_screenshot_out;
    bool auto_play = false;
    int screenshot_delay_ms = -1;

    const QStringList args = QCoreApplication::arguments();
    for (int i = 1; i < args.size(); ++i) {
        const QString& a = args[i];
        if (a == "--screenshot" && i + 1 < args.size()) {
            screenshot_out = args[++i];
        } else if (a == "--open-midi-editor" && i + 1 < args.size()) {
            midi_track_id = args[++i];
        } else if (a == "--editor-screenshot" && i + 1 < args.size()) {
            midi_screenshot_out = args[++i];
        } else if (a == "--open-wave-editor" && i + 1 < args.size()) {
            wave_track_id = args[++i];
        } else if (a == "--wave-screenshot" && i + 1 < args.size()) {
            wave_screenshot_out = args[++i];
        } else if (a == "--open-vst-dialog" && i + 1 < args.size()) {
            vst_track_id = args[++i];
        } else if (a == "--vst-screenshot" && i + 1 < args.size()) {
            vst_screenshot_out = args[++i];
        } else if (a == "--open-vst-native" && i + 1 < args.size()) {
            vst_native_track_ids << args[++i];
        } else if (a == "--vst-native-screenshot" && i + 1 < args.size()) {
            vst_native_screenshot_out = args[++i];
        } else if (a == "--auto-play") {
            auto_play = true;
        } else if (a == "--screenshot-delay-ms" && i + 1 < args.size()) {
            screenshot_delay_ms = args[++i].toInt();
        } else if (!a.startsWith('-')) {
            proj_to_open = a;
        }
    }

    if (!proj_to_open.isEmpty()) {
        win.openProjectFile(proj_to_open);
    }

    win.show();

    ethdaw::MidiEditorWindow* midi_win = nullptr;
    if (!midi_track_id.isEmpty()) {
        midi_win = win.openMidiEditor(midi_track_id);
    }
    ethdaw::WaveEditorWindow* wave_win = nullptr;
    if (!wave_track_id.isEmpty()) {
        wave_win = win.openWaveEditor(wave_track_id);
    }
    ethdaw::Vst3ParamDialog* vst_dlg = nullptr;
    if (!vst_track_id.isEmpty()) {
        vst_dlg = win.openInstrumentDialog(vst_track_id);
    }
    QWidget* vst_native_win = nullptr;
    for (const QString& tid : vst_native_track_ids) {
        QWidget* w = win.openInstrumentEditor(tid);
        if (!vst_native_win) vst_native_win = w;
    }

    if (auto_play) {
        // Press the real Play button shortly after startup (GUI playback path).
        QTimer::singleShot(600, &app, [&win]() {
            for (QPushButton* btn : win.findChildren<QPushButton*>()) {
                if (btn->text() == QStringLiteral("Play")) {
                    btn->click();
                    break;
                }
            }
        });
    }

    // TEMP-TEST (revert): scroll track view down to check pinned ruler
    if (std::getenv("ETHDAW_TEST_SCROLL")) {
        QTimer::singleShot(2000, &app, [&win]() {
            auto areas = win.findChildren<QScrollArea*>();
            if (areas.size() > 1) areas[1]->verticalScrollBar()->setValue(300);
        });
    }

    if (!screenshot_out.isEmpty() || !midi_screenshot_out.isEmpty() ||
        !wave_screenshot_out.isEmpty() || !vst_screenshot_out.isEmpty() ||
        !vst_native_screenshot_out.isEmpty()) {
        const int shot_delay = (screenshot_delay_ms >= 0) ? screenshot_delay_ms
                                                         : (auto_play ? 3000 : 180);
        QTimer::singleShot(shot_delay, &app, [&]() {
            bool ok = true;
            if (!screenshot_out.isEmpty()) {
                QPixmap pm = win.grab();
                if (pm.save(screenshot_out)) {
                    std::cout << "Saved main screenshot: " << screenshot_out.toStdString()
                              << " (" << pm.width() << "x" << pm.height() << ")\n";
                } else ok = false;
            }
            if (!midi_screenshot_out.isEmpty() && midi_win) {
                QPixmap pm = midi_win->grab();
                if (pm.save(midi_screenshot_out)) {
                    std::cout << "Saved MIDI 3-view screenshot: " << midi_screenshot_out.toStdString()
                              << " (" << pm.width() << "x" << pm.height() << ")\n";
                } else ok = false;
            }
            if (!wave_screenshot_out.isEmpty() && wave_win) {
                wave_win->waveWidget()->setSelection(12000, 48000);
                QApplication::processEvents();
                QPixmap pm = wave_win->grab();
                if (pm.save(wave_screenshot_out)) {
                    std::cout << "Saved Wave Editor screenshot: " << wave_screenshot_out.toStdString()
                              << " (" << pm.width() << "x" << pm.height() << ")\n";
                } else ok = false;
            }
            if (!vst_screenshot_out.isEmpty() && vst_dlg) {
                QPixmap pm = vst_dlg->grab();
                if (pm.save(vst_screenshot_out)) {
                    std::cout << "Saved VST3 Param Dialog screenshot: " << vst_screenshot_out.toStdString()
                              << " (" << pm.width() << "x" << pm.height() << ")\n";
                } else ok = false;
            }
            if (!vst_native_screenshot_out.isEmpty() && vst_native_win) {
                QPixmap pm = vst_native_win->grab();
                if (pm.save(vst_native_screenshot_out)) {
                    std::cout << "Saved VST3 Native Editor screenshot: " << vst_native_screenshot_out.toStdString()
                              << " (" << pm.width() << "x" << pm.height() << ")\n";
                } else ok = false;
            }
            app.exit(ok ? 0 : 1);
        });
    }

    return app.exec();
}
