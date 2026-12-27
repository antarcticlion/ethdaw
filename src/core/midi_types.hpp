#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

namespace ethdaw {

enum class MidiEventKind : uint8_t {
    NoteOff         = 0x80,
    NoteOn          = 0x90,
    PolyPressure    = 0xA0,
    ControlChange   = 0xB0,
    ProgramChange   = 0xC0,
    ChannelPressure = 0xD0,
    PitchBend       = 0xE0,
    SysEx           = 0xF0,
    SysExContinued  = 0xF7,
    Meta            = 0xFF
};

struct MidiEvent {
    int64_t tick = 0;           // Absolute tick from start
    MidiEventKind kind = MidiEventKind::NoteOn;
    uint8_t channel = 0;        // 0..15 for channel messages
    uint8_t data1 = 0;          // note/controller/program/LSB
    uint8_t data2 = 0;          // velocity/value/MSB
    uint8_t meta_type = 0;      // for Meta events
    std::vector<uint8_t> bytes; // payload for Meta / SysEx

    bool isChannelEvent() const {
        uint8_t k = static_cast<uint8_t>(kind);
        return k >= 0x80 && k <= 0xE0;
    }

    // 14-bit signed pitch bend (-8192 .. +8191)
    int16_t pitchBendValue() const {
        int raw = static_cast<int>(data1 & 0x7F) | (static_cast<int>(data2 & 0x7F) << 7);
        return static_cast<int16_t>(raw - 8192);
    }

    void setPitchBendValue(int16_t v) {
        int raw = std::clamp(static_cast<int>(v) + 8192, 0, 16383);
        data1 = static_cast<uint8_t>(raw & 0x7F);
        data2 = static_cast<uint8_t>((raw >> 7) & 0x7F);
    }
};

// Paired note representation shared by Piano Roll and Score views
struct MidiNote {
    int64_t start_tick = 0;
    int64_t duration_ticks = 120;
    uint8_t pitch = 60;          // 0..127
    uint8_t velocity = 100;      // 1..127
    uint8_t release_velocity = 0;// 0..127
};

struct TempoEvent {
    int64_t tick = 0;
    uint32_t microseconds_per_quarter = 500000; // 120 BPM

    double bpm() const {
        return microseconds_per_quarter > 0 ? 60000000.0 / static_cast<double>(microseconds_per_quarter) : 120.0;
    }
};

struct TimeSignatureEvent {
    int64_t tick = 0;
    uint8_t numerator = 4;
    uint8_t denominator = 4; // actual denominator (e.g. 4, 8)
    uint8_t clocks_per_metronome = 24;
    uint8_t thirty_seconds_per_quarter = 8;
};

struct KeySignatureEvent {
    int64_t tick = 0;
    int8_t sharps_flats = 0; // -7..+7
    uint8_t is_minor = 0;    // 0 = major, 1 = minor
};

// Project-wide conductor map (PPQN <-> seconds <-> samples)
struct TempoMap {
    uint16_t ppqn = 480;
    std::vector<TempoEvent> tempos;
    std::vector<TimeSignatureEvent> time_signatures;
    std::vector<KeySignatureEvent> key_signatures;

    void ensureDefaults() {
        if (ppqn == 0) ppqn = 480;
        if (tempos.empty() || tempos.front().tick > 0) {
            tempos.insert(tempos.begin(), TempoEvent{0, 500000});
        }
        if (time_signatures.empty() || time_signatures.front().tick > 0) {
            time_signatures.insert(time_signatures.begin(), TimeSignatureEvent{0, 4, 4, 24, 8});
        }
        std::stable_sort(tempos.begin(), tempos.end(),
                         [](const TempoEvent& a, const TempoEvent& b) { return a.tick < b.tick; });
        std::stable_sort(time_signatures.begin(), time_signatures.end(),
                         [](const TimeSignatureEvent& a, const TimeSignatureEvent& b) { return a.tick < b.tick; });
        std::stable_sort(key_signatures.begin(), key_signatures.end(),
                         [](const KeySignatureEvent& a, const KeySignatureEvent& b) { return a.tick < b.tick; });
    }

    double tickToSeconds(int64_t target_tick) const {
        if (target_tick <= 0 || ppqn == 0) return 0.0;
        double sec = 0.0;
        int64_t prev_tick = 0;
        uint32_t current_us = 500000;

        for (const auto& t : tempos) {
            if (t.tick >= target_tick) break;
            if (t.tick > prev_tick) {
                sec += static_cast<double>(t.tick - prev_tick) * (static_cast<double>(current_us) * 1e-6) /
                       static_cast<double>(ppqn);
                prev_tick = t.tick;
            }
            current_us = t.microseconds_per_quarter;
        }
        sec += static_cast<double>(target_tick - prev_tick) * (static_cast<double>(current_us) * 1e-6) /
               static_cast<double>(ppqn);
        return sec;
    }

    int64_t secondsToTick(double target_sec) const {
        if (target_sec <= 0.0 || ppqn == 0) return 0;
        double acc_sec = 0.0;
        int64_t prev_tick = 0;
        uint32_t current_us = 500000;

        for (const auto& t : tempos) {
            if (t.tick > prev_tick) {
                double seg_sec = static_cast<double>(t.tick - prev_tick) * (static_cast<double>(current_us) * 1e-6) /
                                 static_cast<double>(ppqn);
                if (acc_sec + seg_sec >= target_sec) {
                    double rem = target_sec - acc_sec;
                    return prev_tick + static_cast<int64_t>(
                                           std::llround(rem * static_cast<double>(ppqn) /
                                                        (static_cast<double>(current_us) * 1e-6)));
                }
                acc_sec += seg_sec;
                prev_tick = t.tick;
            }
            current_us = t.microseconds_per_quarter;
        }
        double rem = target_sec - acc_sec;
        return prev_tick + static_cast<int64_t>(
                               std::llround(rem * static_cast<double>(ppqn) /
                                            (static_cast<double>(current_us) * 1e-6)));
    }

    int64_t tickToSample(int64_t tick, uint32_t sample_rate) const {
        return static_cast<int64_t>(std::llround(tickToSeconds(tick) * static_cast<double>(sample_rate)));
    }
};

struct SmfTrack {
    std::string name;
    std::vector<MidiEvent> events;
};

struct SmfFile {
    uint16_t format = 1; // 0 or 1
    uint16_t ppqn = 480;
    std::vector<SmfTrack> tracks;
};

// Single-channel (1..16) MIDI editing model shared by Piano Roll, Score, and Event List
struct MidiDocument {
    uint16_t ppqn = 480;
    uint8_t channel = 1; // 1..16 (1 track = 1 MIDI channel)
    std::string track_name;
    TempoMap conductor;

    // Unified event list for this channel (Notes + CC + Program + PitchBend + Aftertouch)
    std::vector<MidiEvent> events;
    // Synchronized note view for Piano Roll & Score
    std::vector<MidiNote> notes;

    // Rebuild notes[] from events[] (FIFO note-on/note-off pairing per pitch)
    void syncNotesFromEvents();

    // Replace NoteOn/NoteOff in events[] with current notes[], preserving CC/PB/PC/etc.
    void syncEventsFromNotes();
};

inline std::string midiPitchToName(uint8_t pitch) {
    static constexpr const char* kNames[12] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    int p = static_cast<int>(pitch & 0x7Fu);
    int octave = (p / 12) - 1;
    return std::string(kNames[p % 12]) + std::to_string(octave);
}

inline std::string midiEventKindName(MidiEventKind kind) {
    switch (kind) {
        case MidiEventKind::NoteOff:         return "NoteOff";
        case MidiEventKind::NoteOn:          return "NoteOn";
        case MidiEventKind::PolyPressure:    return "PolyAT";
        case MidiEventKind::ControlChange:   return "CC";
        case MidiEventKind::ProgramChange:   return "Program";
        case MidiEventKind::ChannelPressure: return "ChanAT";
        case MidiEventKind::PitchBend:       return "PitchBend";
        case MidiEventKind::SysEx:           return "SysEx";
        case MidiEventKind::SysExContinued:  return "SysExCont";
        case MidiEventKind::Meta:            return "Meta";
    }
    return "Unknown";
}

inline std::string formatBarBeatTick(int64_t tick, const TempoMap& tm) {
    uint16_t ppqn = tm.ppqn > 0 ? tm.ppqn : 480;
    int64_t t = std::max<int64_t>(0, tick);
    int num = 4;
    int den = 4;
    if (!tm.time_signatures.empty()) {
        num = std::max<int>(1, tm.time_signatures.front().numerator);
        den = std::max<int>(1, tm.time_signatures.front().denominator);
    }
    int64_t ticks_per_beat = std::max<int64_t>(1, (static_cast<int64_t>(ppqn) * 4) / den);
    int64_t ticks_per_bar = ticks_per_beat * num;
    int64_t bar = (t / ticks_per_bar) + 1;
    int64_t rem = t % ticks_per_bar;
    int64_t beat = (rem / ticks_per_beat) + 1;
    int64_t sub = rem % ticks_per_beat;
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%lld:%lld:%03lld",
                  static_cast<long long>(bar),
                  static_cast<long long>(beat),
                  static_cast<long long>(sub));
    return std::string(buf);
}

} // namespace ethdaw

