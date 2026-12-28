#include "smf_io.hpp"
#include "utf8_path.hpp"

#include <algorithm>
#include <array>
#include <deque>
#include <fstream>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <iconv.h>
#endif

namespace ethdaw {
namespace {

bool isValidUtf8Text(const std::string& s) {
    const auto* p = reinterpret_cast<const uint8_t*>(s.data());
    const size_t n = s.size();
    size_t i = 0;
    while (i < n) {
        const uint8_t c = p[i];
        if (c < 0x80) { ++i; continue; }
        size_t cont = 0;
        uint32_t cp = 0;
        if ((c & 0xE0) == 0xC0) { cont = 1; cp = c & 0x1F; if (cp < 2) return false; }
        else if ((c & 0xF0) == 0xE0) { cont = 2; cp = c & 0x0F; }
        else if ((c & 0xF8) == 0xF0) { cont = 3; cp = c & 0x07; if (cp > 4) return false; }
        else return false;
        if (i + cont >= n) return false;
        for (size_t k = 1; k <= cont; ++k) {
            const uint8_t cc = p[i + k];
            if ((cc & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (cont == 2 && cp < 0x800) return false;
        if (cont == 3 && (cp < 0x10000 || cp > 0x10FFFF)) return false;
        if (cp >= 0xD800 && cp <= 0xDFFF) return false;
        i += cont + 1;
    }
    return true;
}

// SMF text meta events in Japanese files are usually Shift_JIS (CP932).
// Decode to UTF-8 (leaving already-UTF-8 text untouched) so track names
// display correctly; fall back to the raw bytes on any failure.
std::string decodeSmfTextMeta(const uint8_t* data, size_t len) {
    while (len > 0 && data[len - 1] == 0) --len;
    std::string raw(reinterpret_cast<const char*>(data), len);
    if (raw.empty() || isValidUtf8Text(raw)) return raw;
#if defined(_WIN32)
    const int wlen = MultiByteToWideChar(932, 0, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
    if (wlen > 0) {
        std::wstring wide(static_cast<size_t>(wlen), L'\0');
        if (MultiByteToWideChar(932, 0, raw.data(), static_cast<int>(raw.size()), wide.data(), wlen) == wlen) {
            const int ulen = WideCharToMultiByte(CP_UTF8, 0, wide.data(), wlen, nullptr, 0, nullptr, nullptr);
            if (ulen > 0) {
                std::string out(static_cast<size_t>(ulen), '\0');
                if (WideCharToMultiByte(CP_UTF8, 0, wide.data(), wlen, out.data(), ulen, nullptr, nullptr) == ulen)
                    return out;
            }
        }
    }
    return raw;
#else
    iconv_t cd = iconv_open("UTF-8", "CP932");
    if (cd == reinterpret_cast<iconv_t>(-1)) return raw;
    std::string out(raw.size() * 3 + 16, '\0');
    char* in_ptr = out.empty() ? nullptr : const_cast<char*>(raw.data());
    size_t in_left = raw.size();
    char* out_ptr = out.data();
    size_t out_left = out.size();
    const size_t r = iconv(cd, &in_ptr, &in_left, &out_ptr, &out_left);
    iconv_close(cd);
    if (r == static_cast<size_t>(-1)) return raw;
    out.resize(out.size() - out_left);
    return out;
#endif
}

uint16_t readBE16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

uint32_t readBE32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8)  |
           static_cast<uint32_t>(p[3]);
}

void writeBE16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

void writeBE32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

bool readVLQ(const uint8_t* data, size_t end, size_t& pos, uint32_t& out) {
    out = 0;
    for (int i = 0; i < 4; ++i) {
        if (pos >= end) return false;
        uint8_t b = data[pos++];
        out = (out << 7) | (b & 0x7Fu);
        if ((b & 0x80u) == 0) return true;
    }
    return false;
}

void writeVLQ(std::vector<uint8_t>& out, uint32_t v) {
    uint8_t buf[5];
    int n = 0;
    buf[n++] = static_cast<uint8_t>(v & 0x7Fu);
    while ((v >>= 7) != 0) {
        buf[n++] = static_cast<uint8_t>((v & 0x7Fu) | 0x80u);
    }
    for (int i = n - 1; i >= 0; --i) {
        out.push_back(buf[i]);
    }
}

int eventSortPriority(const MidiEvent& e) {
    // At the same tick: Meta -> ProgramChange -> CC/PB -> NoteOff -> NoteOn
    if (e.kind == MidiEventKind::Meta) {
        return (e.meta_type == 0x2F) ? 99 : 0;
    }
    switch (e.kind) {
        case MidiEventKind::ProgramChange:   return 1;
        case MidiEventKind::ControlChange:   return 2;
        case MidiEventKind::PitchBend:       return 3;
        case MidiEventKind::ChannelPressure: return 4;
        case MidiEventKind::PolyPressure:    return 5;
        case MidiEventKind::NoteOff:         return 6;
        case MidiEventKind::NoteOn:          return (e.data2 == 0) ? 6 : 7;
        default:                             return 8;
    }
}

void sortEventsStable(std::vector<MidiEvent>& events) {
    std::stable_sort(events.begin(), events.end(), [](const MidiEvent& a, const MidiEvent& b) {
        if (a.tick != b.tick) return a.tick < b.tick;
        return eventSortPriority(a) < eventSortPriority(b);
    });
}

} // namespace

void MidiDocument::syncNotesFromEvents() {
    notes.clear();
    struct ActiveNote {
        int64_t start_tick;
        uint8_t velocity;
    };
    std::array<std::deque<ActiveNote>, 128> active;

    std::vector<MidiEvent> sorted = events;
    sortEventsStable(sorted);

    for (const auto& ev : sorted) {
        if (ev.kind == MidiEventKind::NoteOn && ev.data2 > 0) {
            uint8_t pitch = ev.data1 & 0x7Fu;
            active[pitch].push_back({ev.tick, ev.data2});
        } else if (ev.kind == MidiEventKind::NoteOff ||
                   (ev.kind == MidiEventKind::NoteOn && ev.data2 == 0)) {
            uint8_t pitch = ev.data1 & 0x7Fu;
            if (!active[pitch].empty()) {
                ActiveNote an = active[pitch].front();
                active[pitch].pop_front();
                MidiNote n;
                n.start_tick = an.start_tick;
                n.duration_ticks = std::max<int64_t>(1, ev.tick - an.start_tick);
                n.pitch = pitch;
                n.velocity = an.velocity;
                n.release_velocity = (ev.kind == MidiEventKind::NoteOff) ? ev.data2 : 0;
                notes.push_back(n);
            }
        }
    }

    // Close any dangling NoteOn with default 1-beat duration
    for (uint8_t p = 0; p < 128; ++p) {
        while (!active[p].empty()) {
            ActiveNote an = active[p].front();
            active[p].pop_front();
            MidiNote n;
            n.start_tick = an.start_tick;
            n.duration_ticks = ppqn > 0 ? ppqn : 480;
            n.pitch = p;
            n.velocity = an.velocity;
            n.release_velocity = 0;
            notes.push_back(n);
        }
    }

    std::stable_sort(notes.begin(), notes.end(), [](const MidiNote& a, const MidiNote& b) {
        if (a.start_tick != b.start_tick) return a.start_tick < b.start_tick;
        return a.pitch < b.pitch;
    });
}

void MidiDocument::syncEventsFromNotes() {
    uint8_t ch0 = static_cast<uint8_t>(std::clamp<int>(channel, 1, 16) - 1);
    std::vector<MidiEvent> kept;
    kept.reserve(events.size() + notes.size() * 2);

    for (const auto& ev : events) {
        if (ev.kind == MidiEventKind::NoteOn || ev.kind == MidiEventKind::NoteOff) {
            continue;
        }
        MidiEvent copy = ev;
        if (copy.isChannelEvent()) copy.channel = ch0;
        kept.push_back(std::move(copy));
    }

    for (const auto& n : notes) {
        MidiEvent on;
        on.tick = std::max<int64_t>(0, n.start_tick);
        on.kind = MidiEventKind::NoteOn;
        on.channel = ch0;
        on.data1 = n.pitch & 0x7Fu;
        on.data2 = std::max<uint8_t>(1, n.velocity & 0x7Fu);
        kept.push_back(on);

        MidiEvent off;
        off.tick = on.tick + std::max<int64_t>(1, n.duration_ticks);
        off.kind = MidiEventKind::NoteOff;
        off.channel = ch0;
        off.data1 = n.pitch & 0x7Fu;
        off.data2 = n.release_velocity & 0x7Fu;
        kept.push_back(off);
    }

    sortEventsStable(kept);
    events = std::move(kept);
}

Result SmfIO::readFile(const std::string& path, SmfFile& out) {
    std::ifstream ifs = openInputFileUtf8(path, std::ios::binary);
    if (!ifs) return Result::fail("Cannot open SMF file: " + path);
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    return decodeBytes(data, out);
}

Result SmfIO::writeFile(const std::string& path, const SmfFile& smf) {
    std::vector<uint8_t> data;
    Result r = encodeBytes(smf, data);
    if (!r) return r;
    std::ofstream ofs = openOutputFileUtf8(path, std::ios::binary);
    if (!ofs) return Result::fail("Cannot open SMF file for writing: " + path);
    ofs.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!ofs) return Result::fail("Failed to write SMF file: " + path);
    return Result::success();
}

Result SmfIO::decodeBytes(const std::vector<uint8_t>& data, SmfFile& out) {
    out = SmfFile{};
    if (data.size() < 14) return Result::fail("SMF too small");
    if (data[0] != 'M' || data[1] != 'T' || data[2] != 'h' || data[3] != 'd') {
        return Result::fail("Missing MThd header");
    }
    uint32_t hdr_len = readBE32(&data[4]);
    if (hdr_len < 6 || 8 + hdr_len > data.size()) {
        return Result::fail("Invalid MThd length");
    }
    out.format = readBE16(&data[8]);
    uint16_t num_tracks = readBE16(&data[10]);
    uint16_t division = readBE16(&data[12]);
    if (out.format > 1) {
        return Result::fail("Unsupported SMF format (only 0 and 1 are supported)");
    }
    if ((division & 0x8000u) != 0) {
        return Result::fail("SMPTE timecode division is not supported");
    }
    out.ppqn = division;
    if (out.ppqn == 0) return Result::fail("Invalid PPQN=0");

    size_t pos = 8 + hdr_len;
    while (pos + 8 <= data.size() && out.tracks.size() < num_tracks) {
        bool is_mtrk = (data[pos] == 'M' && data[pos + 1] == 'T' &&
                        data[pos + 2] == 'r' && data[pos + 3] == 'k');
        uint32_t chunk_len = readBE32(&data[pos + 4]);
        pos += 8;
        if (pos + chunk_len > data.size()) {
            return Result::fail("Truncated SMF chunk");
        }
        size_t chunk_end = pos + chunk_len;
        if (!is_mtrk) {
            pos = chunk_end;
            continue;
        }

        SmfTrack track;
        int64_t abs_tick = 0;
        uint8_t running_status = 0;

        while (pos < chunk_end) {
            uint32_t delta = 0;
            if (!readVLQ(data.data(), chunk_end, pos, delta)) {
                return Result::fail("Invalid VLQ delta time in MTrk");
            }
            abs_tick += delta;
            if (pos >= chunk_end) return Result::fail("Unexpected end of MTrk after delta");

            uint8_t status = data[pos];
            if (status < 0x80u) {
                if (running_status == 0) {
                    return Result::fail("Running status byte without prior status");
                }
                status = running_status;
            } else {
                ++pos;
                if (status < 0xF0u) {
                    running_status = status;
                } else if (status == 0xF0u || status == 0xF7u) {
                    running_status = 0;
                }
            }

            MidiEvent ev;
            ev.tick = abs_tick;

            if (status == 0xFFu) {
                if (pos >= chunk_end) return Result::fail("Truncated Meta event");
                uint8_t meta_type = data[pos++];
                uint32_t meta_len = 0;
                if (!readVLQ(data.data(), chunk_end, pos, meta_len) || pos + meta_len > chunk_end) {
                    return Result::fail("Truncated Meta payload");
                }
                ev.kind = MidiEventKind::Meta;
                ev.meta_type = meta_type;
                ev.bytes.assign(data.begin() + static_cast<ptrdiff_t>(pos),
                                data.begin() + static_cast<ptrdiff_t>(pos + meta_len));
                pos += meta_len;

                if (meta_type == 0x03 && track.name.empty()) {
                    track.name = decodeSmfTextMeta(ev.bytes.data(), ev.bytes.size());
                }
                if (meta_type == 0x2F) {
                    // End of Track; don't store synthetic EOT in event array, jump to chunk_end
                    pos = chunk_end;
                    break;
                }
                track.events.push_back(std::move(ev));
            } else if (status == 0xF0u || status == 0xF7u) {
                uint32_t sysex_len = 0;
                if (!readVLQ(data.data(), chunk_end, pos, sysex_len) || pos + sysex_len > chunk_end) {
                    return Result::fail("Truncated SysEx payload");
                }
                ev.kind = (status == 0xF0u) ? MidiEventKind::SysEx : MidiEventKind::SysExContinued;
                ev.bytes.assign(data.begin() + static_cast<ptrdiff_t>(pos),
                                data.begin() + static_cast<ptrdiff_t>(pos + sysex_len));
                pos += sysex_len;
                track.events.push_back(std::move(ev));
            } else {
                uint8_t high = status & 0xF0u;
                ev.kind = static_cast<MidiEventKind>(high);
                ev.channel = status & 0x0Fu;
                if (high == 0xC0u || high == 0xD0u) {
                    if (pos >= chunk_end) return Result::fail("Truncated 1-byte MIDI message");
                    ev.data1 = data[pos++];
                    ev.data2 = 0;
                } else if (high >= 0x80u && high <= 0xE0u) {
                    if (pos + 1 >= chunk_end) return Result::fail("Truncated 2-byte MIDI message");
                    ev.data1 = data[pos++];
                    ev.data2 = data[pos++];
                } else {
                    return Result::fail("Unsupported MIDI status byte");
                }
                track.events.push_back(std::move(ev));
            }
        }
        out.tracks.push_back(std::move(track));
        pos = chunk_end;
    }

    return Result::success();
}

Result SmfIO::encodeBytes(const SmfFile& smf, std::vector<uint8_t>& out) {
    out.clear();
    if (smf.ppqn == 0 || (smf.ppqn & 0x8000u) != 0) {
        return Result::fail("Invalid PPQN for SMF encoding");
    }
    uint16_t format = (smf.tracks.size() <= 1 && smf.format == 0) ? 0 : 1;

    out.insert(out.end(), {'M', 'T', 'h', 'd'});
    writeBE32(out, 6);
    writeBE16(out, format);
    writeBE16(out, static_cast<uint16_t>(smf.tracks.size()));
    writeBE16(out, smf.ppqn);

    for (const auto& track : smf.tracks) {
        std::vector<MidiEvent> sorted = track.events;
        // Strip any explicit EOT so we write exactly one cleanly at the end
        sorted.erase(std::remove_if(sorted.begin(), sorted.end(), [](const MidiEvent& e) {
                         return e.kind == MidiEventKind::Meta && e.meta_type == 0x2F;
                     }),
                     sorted.end());
        sortEventsStable(sorted);

        std::vector<uint8_t> body;
        int64_t prev_tick = 0;

        for (const auto& ev : sorted) {
            int64_t tick = std::max<int64_t>(prev_tick, ev.tick);
            uint32_t delta = static_cast<uint32_t>(tick - prev_tick);
            prev_tick = tick;
            writeVLQ(body, delta);

            if (ev.kind == MidiEventKind::Meta) {
                body.push_back(0xFFu);
                body.push_back(ev.meta_type);
                writeVLQ(body, static_cast<uint32_t>(ev.bytes.size()));
                body.insert(body.end(), ev.bytes.begin(), ev.bytes.end());
            } else if (ev.kind == MidiEventKind::SysEx || ev.kind == MidiEventKind::SysExContinued) {
                body.push_back(static_cast<uint8_t>(ev.kind));
                writeVLQ(body, static_cast<uint32_t>(ev.bytes.size()));
                body.insert(body.end(), ev.bytes.begin(), ev.bytes.end());
            } else {
                uint8_t status = static_cast<uint8_t>(ev.kind) | (ev.channel & 0x0Fu);
                body.push_back(status);
                body.push_back(ev.data1 & 0x7Fu);
                if (ev.kind != MidiEventKind::ProgramChange &&
                    ev.kind != MidiEventKind::ChannelPressure) {
                    body.push_back(ev.data2 & 0x7Fu);
                }
            }
        }

        // End of Track meta event
        writeVLQ(body, 0);
        body.push_back(0xFFu);
        body.push_back(0x2Fu);
        body.push_back(0x00u);

        out.insert(out.end(), {'M', 'T', 'r', 'k'});
        writeBE32(out, static_cast<uint32_t>(body.size()));
        out.insert(out.end(), body.begin(), body.end());
    }

    return Result::success();
}

TempoMap SmfIO::extractTempoMap(const SmfFile& smf) {
    TempoMap map;
    map.ppqn = smf.ppqn;
    for (const auto& trk : smf.tracks) {
        for (const auto& ev : trk.events) {
            if (ev.kind != MidiEventKind::Meta) continue;
            if (ev.meta_type == 0x51 && ev.bytes.size() == 3) {
                uint32_t us = (static_cast<uint32_t>(ev.bytes[0]) << 16) |
                              (static_cast<uint32_t>(ev.bytes[1]) << 8) |
                              static_cast<uint32_t>(ev.bytes[2]);
                map.tempos.push_back({ev.tick, us});
            } else if (ev.meta_type == 0x58 && ev.bytes.size() == 4) {
                TimeSignatureEvent ts;
                ts.tick = ev.tick;
                ts.numerator = ev.bytes[0];
                ts.denominator = static_cast<uint8_t>(1u << std::min<uint8_t>(ev.bytes[1], 6));
                ts.clocks_per_metronome = ev.bytes[2];
                ts.thirty_seconds_per_quarter = ev.bytes[3];
                map.time_signatures.push_back(ts);
            } else if (ev.meta_type == 0x59 && ev.bytes.size() == 2) {
                KeySignatureEvent ks;
                ks.tick = ev.tick;
                ks.sharps_flats = static_cast<int8_t>(ev.bytes[0]);
                ks.is_minor = ev.bytes[1];
                map.key_signatures.push_back(ks);
            }
        }
    }
    map.ensureDefaults();
    return map;
}

MidiDocument SmfIO::extractChannel(const SmfFile& smf, uint8_t channel_1_to_16) {
    MidiDocument doc;
    doc.ppqn = smf.ppqn;
    doc.channel = static_cast<uint8_t>(std::clamp<int>(channel_1_to_16, 1, 16));
    doc.conductor = extractTempoMap(smf);
    uint8_t ch0 = static_cast<uint8_t>(doc.channel - 1);

    for (const auto& trk : smf.tracks) {
        bool track_has_ch = false;
        for (const auto& ev : trk.events) {
            if (ev.isChannelEvent() && ev.channel == ch0) {
                doc.events.push_back(ev);
                track_has_ch = true;
            } else if (ch0 == 0 &&
                       (ev.kind == MidiEventKind::SysEx ||
                        ev.kind == MidiEventKind::SysExContinued)) {
                // Device-global SysEx (GS/XG/GM mode resets and setups) rides
                // along only in channel 1's document (avoid 16x duplication).
                doc.events.push_back(ev);
            }
        }
        if (track_has_ch && doc.track_name.empty() && !trk.name.empty()) {
            doc.track_name = trk.name;
        }
    }
    sortEventsStable(doc.events);
    doc.syncNotesFromEvents();
    return doc;
}

void SmfIO::mergeChannelIntoSmf(SmfFile& smf, const MidiDocument& doc) {
    uint8_t ch0 = static_cast<uint8_t>(std::clamp<int>(doc.channel, 1, 16) - 1);
    if (smf.ppqn == 0) smf.ppqn = doc.ppqn;

    // Locate first track that previously contained events for ch0, while removing old ch0 events everywhere
    int target_track_idx = -1;
    for (size_t i = 0; i < smf.tracks.size(); ++i) {
        auto& evs = smf.tracks[i].events;
        size_t before = evs.size();
        evs.erase(std::remove_if(evs.begin(), evs.end(), [ch0](const MidiEvent& e) {
                      return e.isChannelEvent() && e.channel == ch0;
                  }),
                  evs.end());
        if (evs.size() < before && target_track_idx < 0) {
            target_track_idx = static_cast<int>(i);
        }
    }

    if (target_track_idx < 0) {
        if (smf.format == 0 && !smf.tracks.empty()) {
            target_track_idx = 0;
        } else {
            SmfTrack new_trk;
            new_trk.name = doc.track_name;
            if (!doc.track_name.empty()) {
                MidiEvent name_ev;
                name_ev.tick = 0;
                name_ev.kind = MidiEventKind::Meta;
                name_ev.meta_type = 0x03;
                name_ev.bytes.assign(doc.track_name.begin(), doc.track_name.end());
                new_trk.events.push_back(std::move(name_ev));
            }
            smf.tracks.push_back(std::move(new_trk));
            target_track_idx = static_cast<int>(smf.tracks.size() - 1);
            if (smf.tracks.size() > 1) smf.format = 1;
        }
    }

    auto& dest = smf.tracks[static_cast<size_t>(target_track_idx)].events;
    for (const auto& ev : doc.events) {
        if (!ev.isChannelEvent()) continue;
        MidiEvent copy = ev;
        copy.channel = ch0;
        // Rescale tick if doc.ppqn differs from smf.ppqn
        if (doc.ppqn != smf.ppqn && doc.ppqn > 0) {
            copy.tick = (copy.tick * smf.ppqn + doc.ppqn / 2) / doc.ppqn;
        }
        dest.push_back(std::move(copy));
    }
    sortEventsStable(dest);
}

SmfFile SmfIO::buildSmfFromDocument(const MidiDocument& doc) {
    SmfFile smf;
    smf.format = 1;
    smf.ppqn = doc.ppqn > 0 ? doc.ppqn : 480;

    // Track 0: Conductor
    SmfTrack conductor_trk;
    conductor_trk.name = "Conductor";
    TempoMap tm = doc.conductor;
    tm.ppqn = smf.ppqn;
    tm.ensureDefaults();

    for (const auto& t : tm.tempos) {
        MidiEvent ev;
        ev.tick = t.tick;
        ev.kind = MidiEventKind::Meta;
        ev.meta_type = 0x51;
        ev.bytes = {
            static_cast<uint8_t>((t.microseconds_per_quarter >> 16) & 0xFF),
            static_cast<uint8_t>((t.microseconds_per_quarter >> 8) & 0xFF),
            static_cast<uint8_t>(t.microseconds_per_quarter & 0xFF)
        };
        conductor_trk.events.push_back(std::move(ev));
    }
    for (const auto& ts : tm.time_signatures) {
        uint8_t denom_pow = 0;
        uint8_t d = ts.denominator;
        while (d > 1) { d >>= 1; ++denom_pow; }
        MidiEvent ev;
        ev.tick = ts.tick;
        ev.kind = MidiEventKind::Meta;
        ev.meta_type = 0x58;
        ev.bytes = {ts.numerator, denom_pow, ts.clocks_per_metronome, ts.thirty_seconds_per_quarter};
        conductor_trk.events.push_back(std::move(ev));
    }
    for (const auto& ks : tm.key_signatures) {
        MidiEvent ev;
        ev.tick = ks.tick;
        ev.kind = MidiEventKind::Meta;
        ev.meta_type = 0x59;
        ev.bytes = {static_cast<uint8_t>(ks.sharps_flats), ks.is_minor};
        conductor_trk.events.push_back(std::move(ev));
    }
    sortEventsStable(conductor_trk.events);
    smf.tracks.push_back(std::move(conductor_trk));

    // Track 1: Single channel track
    SmfTrack ch_trk;
    ch_trk.name = doc.track_name;
    if (!doc.track_name.empty()) {
        MidiEvent name_ev;
        name_ev.tick = 0;
        name_ev.kind = MidiEventKind::Meta;
        name_ev.meta_type = 0x03;
        name_ev.bytes.assign(doc.track_name.begin(), doc.track_name.end());
        ch_trk.events.push_back(std::move(name_ev));
    }
    uint8_t ch0 = static_cast<uint8_t>(std::clamp<int>(doc.channel, 1, 16) - 1);
    for (const auto& ev : doc.events) {
        if (!ev.isChannelEvent()) continue;
        MidiEvent copy = ev;
        copy.channel = ch0;
        ch_trk.events.push_back(std::move(copy));
    }
    sortEventsStable(ch_trk.events);
    smf.tracks.push_back(std::move(ch_trk));

    return smf;
}

Result SmfIO::saveChannelToFile(const std::string& path, const MidiDocument& doc) {
    SmfFile smf;
    std::ifstream probe = openInputFileUtf8(path, std::ios::binary);
    if (probe.good()) {
        probe.close();
        Result r = readFile(path, smf);
        if (!r) return r;
        mergeChannelIntoSmf(smf, doc);
    } else {
        smf = buildSmfFromDocument(doc);
    }
    return writeFile(path, smf);
}

} // namespace ethdaw

