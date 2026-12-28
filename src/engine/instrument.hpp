#pragma once

#include "core/audio_buffer.hpp"
#include "core/midi_types.hpp"
#include "core/types.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace ethdaw {

// Sample-accurate MIDI event scheduled within the current audio processing block
struct ScheduledMidiEvent {
    uint32_t sample_offset = 0; // 0 .. num_frames - 1
    MidiEvent event;
};

struct InstrumentParamInfo {
    uint32_t id = 0;
    std::string title;
    std::string short_title;
    std::string units;
    int32_t step_count = 0;
    double default_normalized = 0.0;
    double current_normalized = 0.0;
    bool can_automate = true;
    bool read_only = false;
    bool is_hidden = false;
};

struct ProcessTransportInfo {
    int64_t sample_pos = 0;
    double tempo_bpm = 120.0;
    int32_t time_sig_num = 4;
    int32_t time_sig_den = 4;
    bool playing = true;
};

// Abstract instrument interface implemented by BuiltinSynth (Step 2) and Vst3Instrument (Step 6)
class IInstrument {
public:
    virtual ~IInstrument() = default;

    virtual std::string name() const = 0;
    virtual std::string pluginPath() const { return ""; }
    virtual bool isVst3() const { return false; }
    virtual uint32_t outputChannels() const { return 2; }

    virtual void prepare(uint32_t sample_rate, uint32_t max_block_size) = 0;
    virtual void setOfflineMode(bool offline) { (void)offline; }
    virtual void setTransportInfo(const ProcessTransportInfo& info) { (void)info; }
    virtual void reset() = 0;
    virtual void allNotesOff() = 0;
    virtual void setPreset(int preset_index) { (void)preset_index; }
    // "B<msb>/<lsb> P<n>: <patch name>" for a MIDI channel, or "" when the
    // instrument cannot report it (host UIs show it per track).
    virtual std::string channelBankPatchLabel(int channel) const { (void)channel; return ""; }

    // Parameter enumeration & control (implemented by Vst3Instrument; optional for BuiltinSynth)
    virtual std::vector<InstrumentParamInfo> getParameters() const { return {}; }
    virtual double getParameterNormalized(uint32_t param_id) const { (void)param_id; return 0.0; }
    virtual bool setParameterNormalized(uint32_t param_id, double value_0_to_1) {
        (void)param_id; (void)value_0_to_1; return false;
    }
    virtual std::string formatParameterValue(uint32_t param_id, double value_0_to_1) const {
        (void)param_id;
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.3f", value_0_to_1);
        return buf;
    }

    // State persistence (IBStream binary blob for VST3)
    virtual Result saveState(std::vector<uint8_t>& out_bytes) const {
        out_bytes.clear();
        return Result::success();
    }
    virtual Result loadState(const std::vector<uint8_t>& bytes) {
        (void)bytes;
        return Result::success();
    }

    // Render `num_frames` into `out_buffer` (pre-allocated with >= outputChannels() and >= num_frames).
    // `events` must be sorted by `sample_offset` ascending.
    virtual void processBlock(const std::vector<ScheduledMidiEvent>& events,
                              AudioBuffer& out_buffer,
                              uint32_t num_frames) = 0;

    // FX-insert processing: transform `in_buffer` into `out_buffer`
    // (channel counts may differ; the host adapts). Default is a copy
    // passthrough for non-FX-capable implementations (e.g. BuiltinSynth).
    virtual void processBlockFx(const std::vector<ScheduledMidiEvent>& events,
                                AudioBuffer& in_buffer,
                                AudioBuffer& out_buffer,
                                uint32_t num_frames) {
        (void)events;
        uint32_t ch = std::min({static_cast<uint32_t>(in_buffer.numChannels()),
                                  static_cast<uint32_t>(out_buffer.numChannels()), 8u});
        uint32_t frames = std::min({num_frames,
                                        static_cast<uint32_t>(in_buffer.numFrames()),
                                        static_cast<uint32_t>(out_buffer.numFrames())});
        for (uint32_t c = 0; c < ch; ++c) {
            std::copy(in_buffer.channels[c].begin(),
                      in_buffer.channels[c].begin() + frames,
                      out_buffer.channels[c].begin());
        }
        for (uint32_t c = ch; c < out_buffer.numChannels() && c < 8; ++c) {
            std::fill(out_buffer.channels[c].begin(),
                      out_buffer.channels[c].begin() + num_frames, 0.0f);
        }
    }
};

} // namespace ethdaw
