#pragma once

#include "midi_types.hpp"
#include "types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ethdaw {

enum class InstrumentType {
    BuiltinSynth,
    Vst3
};

struct InstrumentSlot {
    std::string id;          // Unique identifier (e.g. "inst_1")
    std::string name;        // Display name
    InstrumentType type = InstrumentType::BuiltinSynth;
    std::string plugin_path; // Path to .vst3 bundle (for Vst3)
    std::string class_id;    // 32-char hex FUID (for Vst3)
    std::string state_file;  // Relative path to external state asset (e.g. "assets/states/inst_1.vststate")
    int preset_index = 0;    // Builtin synth preset or VST program hint
};

// One VST3 effect inserted in a track FX chain or on the master bus.
// FX slots are instantiated as audio-input processors (unlike instruments).
struct FxSlot {
    std::string id;
    std::string name;
    std::string plugin_path; // Path to .vst3 bundle
    std::string class_id;    // 32-char hex FUID
    std::string state_file;  // Relative path to external .vststate asset
    bool enabled = true;
};

enum class TrackKind {
    Midi,
    Audio
};

// One placed waveform on an audio track lane (placements may overlap).
struct AudioClip {
    std::string file;              // Relative path to external WAV/FLAC
    int64_t start_sample = 0;      // Placement offset on timeline
    int64_t trim_start_sample = 0; // Non-destructive trim start within source file
    int64_t trim_end_sample = -1;  // -1 = full file length
    int64_t fade_in_samples = 0;
    int64_t fade_out_samples = 0;
    float clip_gain_db = 0.0f;

    int64_t lengthSamples(int64_t src_frames) const {
        const int64_t t0 = std::clamp<int64_t>(trim_start_sample, 0, src_frames);
        const int64_t t1 = (trim_end_sample >= 0)
                               ? std::min<int64_t>(trim_end_sample, src_frames)
                               : src_frames;
        return std::max<int64_t>(0, t1 - t0);
    }
};

struct Track {
    std::string id;
    TrackKind kind = TrackKind::Midi;
    std::string name;
    std::string color_hex = "#4A90E2";

    // Common mixer strip parameters
    float volume_db = 0.0f;
    float pan_x = 0.0f;      // -1.0 (Left) .. +1.0 (Right)
    float pan_y = 1.0f;      // -1.0 (Rear) .. +1.0 (Front) for surround panning
    float lfe_send_db = -120.0f;
    bool mute = false;
    bool selected = false; // Select (S): audition set + export/freeze target
    bool collapsed = false; // Track row folded to CH + name only (UI state)

    // MIDI track fields (1 track = 1 MIDI CH + 1 InstrumentSlot)
    std::string midi_file;     // Relative path to external SMF (e.g. "assets/midi/song.mid")
    uint8_t midi_channel = 1;  // Fixed 1..16
    std::string instrument_id; // References InstrumentSlot::id (primary)
    // Additional layered instruments receiving the same MIDI channel
    // (references InstrumentSlot::id; may be empty)
    std::vector<std::string> instrument_ids_extra;
    // Ordered effect insert chain applied after the instrument(s)
    std::vector<FxSlot> fx_slots;

    // Primary instrument plus extras (skips empties / duplicates of primary)
    std::vector<std::string> allInstrumentIds() const {
        std::vector<std::string> ids;
        if (!instrument_id.empty()) ids.push_back(instrument_id);
        for (const auto& e : instrument_ids_extra) {
            if (e.empty() || e == instrument_id) continue;
            bool dup = false;
            for (const auto& x : ids) if (x == e) { dup = true; break; }
            if (!dup) ids.push_back(e);
        }
        return ids;
    }

    // Audio track fields (1 track = 1 lane holding 1..N placed waveforms)
    uint32_t channels = 2;     // 1..8 (from the first loaded clip)
    ChannelLayout channel_layout = ChannelLayout::Stereo;
    uint32_t channel_mask = kMaskStereo;
    std::vector<AudioClip> clips;

    const AudioClip* primaryClip() const {
        return clips.empty() ? nullptr : &clips.front();
    }
    AudioClip* primaryClip() {
        return clips.empty() ? nullptr : &clips.front();
    }
    void setSingleClip(const AudioClip& c) { clips = {c}; }
};

struct MasterBusConfig {
    ChannelLayout layout = ChannelLayout::Stereo;
    uint32_t channels = 2;
    uint32_t channel_mask = kMaskStereo;
    float volume_db = 0.0f;
    // Ordered effect insert chain applied after mixdown, before master volume
    std::vector<FxSlot> fx_slots;
};

struct Project {
    static constexpr int kCurrentFormatVersion = 1;

    int format_version = kCurrentFormatVersion;
    std::string name = "Untitled";
    uint32_t sample_rate = 48000;
    uint16_t ppqn = 480;

    MasterBusConfig master_bus;
    TempoMap conductor;
    std::vector<InstrumentSlot> instruments;
    std::vector<Track> tracks;

    // Runtime base directory of the loaded/saved .ethdaw file (not serialized)
    std::string base_dir;

    const InstrumentSlot* findInstrument(const std::string& inst_id) const;
    const Track* findTrack(const std::string& track_id) const;
    Track* findTrack(const std::string& track_id);

    // Resolve an asset relative path against project base_dir (or return absolute path unchanged)
    std::string resolveAssetPath(const std::string& rel_or_abs) const;

    // Validate strict invariants (1 track = 1CH + 1 instrument for MIDI; 1 file 1..8ch for Audio)
    Result validate() const;

    // Save/Load .ethdaw manifest (JSON) leaving all external assets untouched as separate files
    static Result saveFile(const std::string& ethdaw_path, const Project& project);
    static Result loadFile(const std::string& ethdaw_path, Project& out);
};

} // namespace ethdaw
