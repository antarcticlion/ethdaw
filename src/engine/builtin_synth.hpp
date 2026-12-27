#pragma once

#include "engine/instrument.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ethdaw {

// Zero-dependency polyphonic synthesizer for built-in MIDI playback & testing.
// Presets:
//   0: Warm Poly Saw
//   1: FM Electric Piano
//   2: Analog Sub Bass
//   3: Soft Stereo Pad
//   4: Bright Pluck Lead
//   5: Synth Drum Kit (also auto-selected on MIDI CH10 / channel index 9)
class BuiltinSynth : public IInstrument {
public:
    static constexpr int kMaxVoices = 32;
    static constexpr int kNumPresets = 6;

    explicit BuiltinSynth(int preset_index = 0);

    std::string name() const override;
    uint32_t outputChannels() const override { return 2; }

    void prepare(uint32_t sample_rate, uint32_t max_block_size) override;
    void reset() override;
    void allNotesOff() override;
    void setPreset(int preset_index) override;

    void processBlock(const std::vector<ScheduledMidiEvent>& events,
                      AudioBuffer& out_buffer,
                      uint32_t num_frames) override;

    static std::string presetName(int preset_index);
    int activeVoiceCount() const;

private:
    struct ChannelState {
        float volume = 1.0f;       // CC7
        float expression = 1.0f;   // CC11
        float pan = 0.0f;          // CC10 (-1..+1)
        float pitch_bend_st = 0.0f;// PitchBend in semitones (+/-2)
        float mod_wheel = 0.0f;    // CC1 (0..1)
        float brightness = 0.5f;   // CC74 (0..1)
        bool sustain = false;      // CC64
        int program = -1;          // -1 = use default preset_
    };

    enum class EnvStage { Idle, Attack, Decay, Sustain, Release };

    struct Voice {
        bool active = false;
        bool held = false;
        bool sustained = false;
        uint8_t channel = 0;
        uint8_t note = 60;
        float velocity = 0.0f;
        int preset = 0;
        uint64_t age = 0;

        // Oscillator & modulation state
        double phase1 = 0.0;
        double phase2 = 0.0;
        double lfo_phase = 0.0;
        uint32_t noise_state = 0x12345678u;

        // Envelope
        EnvStage env_stage = EnvStage::Idle;
        float env_level = 0.0f;
        float env_attack_inc = 0.01f;
        float env_decay_mul = 0.999f;
        float env_sustain = 0.7f;
        float env_release_mul = 0.999f;

        // 2-pole State Variable Filter (TPT / Chamberlin hybrid)
        float svf_ic1 = 0.0f;
        float svf_ic2 = 0.0f;
        float base_cutoff_hz = 4000.0f;
        float resonance = 0.2f;

        // Drum helper
        bool is_drum = false;
        uint8_t drum_note = 36;
        float drum_pitch_env = 0.0f;
        float drum_amp_env = 0.0f;
        float drum_noise_env = 0.0f;
        float drum_hp_prev = 0.0f;
    };

    uint32_t sample_rate_ = 48000;
    int default_preset_ = 0;
    uint64_t voice_counter_ = 0;
    std::array<ChannelState, 16> ch_state_;
    std::array<Voice, kMaxVoices> voices_;

    void handleMidiEvent(const MidiEvent& ev);
    void triggerNoteOn(uint8_t ch, uint8_t note, uint8_t vel);
    void triggerNoteOff(uint8_t ch, uint8_t note);
    void releaseSustained(uint8_t ch);
    void renderSubBlock(AudioBuffer& out, uint32_t start_frame, uint32_t count);

    static float polyBlep(double t, double dt);
    static float nextNoise(uint32_t& state);
};

} // namespace ethdaw
