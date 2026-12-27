#include "ui/event_list_widget.hpp"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>

namespace ethdaw {

EventListWidget::EventListWidget(MidiEditSession* session, QWidget* parent)
    : QWidget(parent), session_(session) {
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(4);

    // Compact action toolbar
    auto* bar = new QHBoxLayout();
    bar->setContentsMargins(4, 4, 4, 0);
    bar->setSpacing(4);

    auto* add_note_btn = new QPushButton("+ Note", this);
    auto* add_cc_btn   = new QPushButton("+ CC", this);
    auto* add_pc_btn   = new QPushButton("+ Prog", this);
    auto* add_pb_btn   = new QPushButton("+ Bend", this);
    auto* del_btn      = new QPushButton("Delete", this);

    for (auto* b : {add_note_btn, add_cc_btn, add_pc_btn, add_pb_btn, del_btn}) {
        b->setStyleSheet(
            "QPushButton { background: #343A44; color: #E2E6EE; border: 1px solid #4A5260; "
            "border-radius: 3px; padding: 2px 7px; font-size: 10px; }"
            "QPushButton:hover { background: #454E5C; }"
        );
        bar->addWidget(b);
    }
    bar->addStretch(1);
    lay->addLayout(bar);

    // Event table
    table_ = new QTableWidget(this);
    table_->setColumnCount(8);
    table_->setHorizontalHeaderLabels({"#", "Tick", "Bar:Beat:Tick", "Kind", "Ch", "Data1", "Data2", "Detail"});
    table_->verticalHeader()->setVisible(false);
    table_->verticalHeader()->setDefaultSectionSize(20);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setAlternatingRowColors(true);
    table_->setStyleSheet(
        "QTableWidget { background: #1E2126; alternate-background-color: #242830; color: #E2E6EE; "
        "gridline-color: #363C46; font-family: monospace; font-size: 11px; border: none; }"
        "QHeaderView::section { background: #2B303A; color: #C8D0DC; border: 1px solid #3C424E; padding: 3px; font-size: 10px; }"
    );

    table_->setColumnWidth(0, 28);
    table_->setColumnWidth(1, 52);
    table_->setColumnWidth(2, 74);
    table_->setColumnWidth(3, 62);
    table_->setColumnWidth(4, 28);
    table_->setColumnWidth(5, 48);
    table_->setColumnWidth(6, 46);
    table_->horizontalHeader()->setStretchLastSection(true);
    lay->addWidget(table_, 1);

    connect(add_note_btn, &QPushButton::clicked, this, &EventListWidget::onAddNote);
    connect(add_cc_btn,   &QPushButton::clicked, this, &EventListWidget::onAddCC);
    connect(add_pc_btn,   &QPushButton::clicked, this, &EventListWidget::onAddProgram);
    connect(add_pb_btn,   &QPushButton::clicked, this, &EventListWidget::onAddPitchBend);
    connect(del_btn,      &QPushButton::clicked, this, &EventListWidget::onDeleteSelected);
    connect(table_, &QTableWidget::itemChanged, this, &EventListWidget::onItemChanged);

    if (session_) {
        connect(session_, &MidiEditSession::documentChanged, this, &EventListWidget::refreshFromSession);
        refreshFromSession();
    }
}

QString EventListWidget::describeEvent(const MidiEvent& ev) {
    switch (ev.kind) {
        case MidiEventKind::NoteOn:
            return QString("%1 vel=%2")
                .arg(QString::fromStdString(midiPitchToName(ev.data1)))
                .arg(ev.data2);
        case MidiEventKind::NoteOff:
            return QString("%1 rel=%2")
                .arg(QString::fromStdString(midiPitchToName(ev.data1)))
                .arg(ev.data2);
        case MidiEventKind::ControlChange: {
            const char* cc_name = "";
            switch (ev.data1) {
                case 1:  cc_name = "Mod"; break;
                case 7:  cc_name = "Vol"; break;
                case 10: cc_name = "Pan"; break;
                case 11: cc_name = "Expr"; break;
                case 64: cc_name = "Sustain"; break;
                case 74: cc_name = "Cutoff"; break;
                default: break;
            }
            return QString("CC#%1%2 = %3")
                .arg(ev.data1)
                .arg(cc_name[0] ? QString("(%1)").arg(cc_name) : QString())
                .arg(ev.data2);
        }
        case MidiEventKind::ProgramChange:
            return QString("Prog #%1").arg(ev.data1);
        case MidiEventKind::PitchBend:
            return QString("Bend %1%2")
                .arg(ev.pitchBendValue() >= 0 ? "+" : "")
                .arg(ev.pitchBendValue());
        case MidiEventKind::ChannelPressure:
            return QString("ChanAT %1").arg(ev.data1);
        case MidiEventKind::PolyPressure:
            return QString("PolyAT %1=%2")
                .arg(QString::fromStdString(midiPitchToName(ev.data1)))
                .arg(ev.data2);
        default:
            return QString::fromStdString(midiEventKindName(ev.kind));
    }
}

bool EventListWidget::parseKindString(const QString& text, MidiEventKind& out) {
    QString s = text.trimmed().toLower();
    if (s == "noteon" || s == "note on")        { out = MidiEventKind::NoteOn; return true; }
    if (s == "noteoff" || s == "note off")      { out = MidiEventKind::NoteOff; return true; }
    if (s == "cc" || s == "controlchange")      { out = MidiEventKind::ControlChange; return true; }
    if (s == "program" || s == "pc" || s == "programchange") { out = MidiEventKind::ProgramChange; return true; }
    if (s == "pitchbend" || s == "bend" || s == "pb") { out = MidiEventKind::PitchBend; return true; }
    if (s == "chanat" || s == "channelpressure"){ out = MidiEventKind::ChannelPressure; return true; }
    if (s == "polyat" || s == "polypressure")   { out = MidiEventKind::PolyPressure; return true; }
    return false;
}

void EventListWidget::refreshFromSession() {
    if (!session_) return;
    updating_ = true;
    const auto& doc = session_->document();
    const auto& evs = doc.events;

    int prev_row = table_->currentRow();
    table_->setRowCount(static_cast<int>(evs.size()));

    auto makeItem = [](const QString& text, bool editable, Qt::Alignment align = Qt::AlignLeft | Qt::AlignVCenter) {
        auto* it = new QTableWidgetItem(text);
        it->setTextAlignment(static_cast<int>(align));
        if (!editable) {
            it->setFlags(it->flags() & ~Qt::ItemIsEditable);
            it->setForeground(QColor(148, 158, 174));
        }
        return it;
    };

    for (size_t i = 0; i < evs.size(); ++i) {
        const auto& ev = evs[i];
        int row = static_cast<int>(i);

        QString d1_str = (ev.kind == MidiEventKind::PitchBend)
                             ? QString::number(ev.pitchBendValue())
                             : QString::number(ev.data1);
        QString d2_str = (ev.kind == MidiEventKind::ProgramChange ||
                          ev.kind == MidiEventKind::ChannelPressure ||
                          ev.kind == MidiEventKind::PitchBend)
                             ? "-"
                             : QString::number(ev.data2);

        table_->setItem(row, 0, makeItem(QString::number(row), false, Qt::AlignRight | Qt::AlignVCenter));
        table_->setItem(row, 1, makeItem(QString::number(ev.tick), true, Qt::AlignRight | Qt::AlignVCenter));
        table_->setItem(row, 2, makeItem(QString::fromStdString(formatBarBeatTick(ev.tick, doc.conductor)), false));
        table_->setItem(row, 3, makeItem(QString::fromStdString(midiEventKindName(ev.kind)), true));
        table_->setItem(row, 4, makeItem(QString::number(doc.channel), false, Qt::AlignCenter));
        table_->setItem(row, 5, makeItem(d1_str, true, Qt::AlignRight | Qt::AlignVCenter));
        table_->setItem(row, 6, makeItem(d2_str, d2_str != "-", Qt::AlignRight | Qt::AlignVCenter));
        table_->setItem(row, 7, makeItem(describeEvent(ev), false));
    }

    if (prev_row >= 0 && prev_row < table_->rowCount()) {
        table_->selectRow(prev_row);
    }
    updating_ = false;
}

void EventListWidget::onItemChanged(QTableWidgetItem* item) {
    if (updating_ || !session_ || !item) return;
    int row = item->row();
    int col = item->column();
    const auto& evs = session_->document().events;
    if (row < 0 || static_cast<size_t>(row) >= evs.size()) return;

    MidiEvent ev = evs[static_cast<size_t>(row)];
    bool ok = false;
    QString txt = item->text().trimmed();

    if (col == 1) {
        long long t = txt.toLongLong(&ok);
        if (!ok || t < 0) { refreshFromSession(); return; }
        ev.tick = static_cast<int64_t>(t);
        session_->updateEvent(row, ev, "Edit Event Tick");
    } else if (col == 3) {
        MidiEventKind k{};
        if (!parseKindString(txt, k)) { refreshFromSession(); return; }
        ev.kind = k;
        session_->updateEvent(row, ev, "Edit Event Kind");
    } else if (col == 5) {
        int val = txt.toInt(&ok);
        if (!ok) { refreshFromSession(); return; }
        if (ev.kind == MidiEventKind::PitchBend) {
            ev.setPitchBendValue(static_cast<int16_t>(std::clamp(val, -8192, 8191)));
        } else {
            ev.data1 = static_cast<uint8_t>(std::clamp(val, 0, 127));
        }
        session_->updateEvent(row, ev, "Edit Event Data1");
    } else if (col == 6) {
        int val = txt.toInt(&ok);
        if (!ok) { refreshFromSession(); return; }
        ev.data2 = static_cast<uint8_t>(std::clamp(val, 0, 127));
        session_->updateEvent(row, ev, "Edit Event Data2");
    }
}

void EventListWidget::onAddNote() {
    if (!session_) return;
    int64_t tick = 0;
    int row = table_->currentRow();
    const auto& evs = session_->document().events;
    if (row >= 0 && static_cast<size_t>(row) < evs.size()) {
        tick = evs[static_cast<size_t>(row)].tick;
    }
    session_->addNote({tick, 240, 60, 100, 0});
}

void EventListWidget::onAddCC() {
    if (!session_) return;
    int64_t tick = 0;
    int row = table_->currentRow();
    const auto& evs = session_->document().events;
    if (row >= 0 && static_cast<size_t>(row) < evs.size()) tick = evs[static_cast<size_t>(row)].tick;
    uint8_t ch0 = static_cast<uint8_t>(std::clamp<int>(session_->document().channel, 1, 16) - 1);
    session_->addEvent({tick, MidiEventKind::ControlChange, ch0, 74, 96, 0, {}}, "Add CC");
}

void EventListWidget::onAddProgram() {
    if (!session_) return;
    int64_t tick = 0;
    int row = table_->currentRow();
    const auto& evs = session_->document().events;
    if (row >= 0 && static_cast<size_t>(row) < evs.size()) tick = evs[static_cast<size_t>(row)].tick;
    uint8_t ch0 = static_cast<uint8_t>(std::clamp<int>(session_->document().channel, 1, 16) - 1);
    session_->addEvent({tick, MidiEventKind::ProgramChange, ch0, 0, 0, 0, {}}, "Add Program Change");
}

void EventListWidget::onAddPitchBend() {
    if (!session_) return;
    int64_t tick = 0;
    int row = table_->currentRow();
    const auto& evs = session_->document().events;
    if (row >= 0 && static_cast<size_t>(row) < evs.size()) tick = evs[static_cast<size_t>(row)].tick;
    uint8_t ch0 = static_cast<uint8_t>(std::clamp<int>(session_->document().channel, 1, 16) - 1);
    MidiEvent ev{tick, MidiEventKind::PitchBend, ch0, 0, 0, 0, {}};
    ev.setPitchBendValue(0);
    session_->addEvent(ev, "Add Pitch Bend");
}

void EventListWidget::onDeleteSelected() {
    if (!session_) return;
    int row = table_->currentRow();
    if (row >= 0 && static_cast<size_t>(row) < session_->document().events.size()) {
        session_->removeEvent(row);
    }
}

} // namespace ethdaw
