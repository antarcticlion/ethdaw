#include "engine/builtin_synth.hpp"

#include <algorithm>
#include <cmath>

namespace ethdaw {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;

float midiNoteToHz(double note) {
    return static_cast<float>(440.0 * std::pow(2.0, (note - 69.0) / 12.0));
}

} // namespace

BuiltinSynth::BuiltinSynth(int preset_index)
    : default_preset_(std::clamp(preset_index, 0, kNumPresets - 1)) {
    reset();
}

std::string BuiltinSynth::name() const {
    return "BuiltinSynth (" + presetName(default_preset_) + ")";
}

std::string BuiltinSynth::presetName(int preset_index) {
    switch (preset_index) {
        case 0: return "Warm Poly Saw";
        case 1: return "FM Electric Piano";
        case 2: return "Analog Sub Bass";
        case 3: return "Soft Stereo Pad";
        case 4: return "Bright Pluck Lead";
        case 5: return "Synth Drum Kit";
        default: return "Warm Poly Saw";
    }
}

void BuiltinSynth::prepare(uint32_t sample_rate, uint32_t max_block_size) {
    (void)max_block_size;
    sample_rate_ = (sample_rate > 0) ? sample_rate : 48000;
    reset();
}

void BuiltinSynth::reset() {
    voice_counter_ = 0;
    for (auto& cs : ch_state_) {
        cs = ChannelState{};
    }
    for (auto& v : voices_) {
        v = Voice{};
    }
}

void BuiltinSynth::allNotesOff() {
    for (auto& cs : ch_state_) {
        cs.sustain = false;
    }
    for (auto& v : voices_) {
        if (v.active && !v.is_drum) {
            v.held = false;
            v.sustained = false;
            v.env_stage = EnvStage::Release;
        }
    }
}

void BuiltinSynth::setPreset(int preset_index) {
    default_preset_ = std::clamp(preset_index, 0, kNumPresets - 1);
}

int BuiltinSynth::activeVoiceCount() const {
    int n = 0;
    for (const auto& v : voices_) {
        if (v.active) ++n;
    }
    return n;
}

float BuiltinSynth::polyBlep(double t, double dt) {
    if (dt <= 0.0) return 0.0f;
    if (t < dt) {
        double x = t / dt;
        return static_cast<float>(x + x - x * x - 1.0);
    }
    if (t > 1.0 - dt) {
        double x = (t - 1.0) / dt;
        return static_cast<float>(x * x + x + x + 1.0);
    }
    return 0.0f;
}

float BuiltinSynth::nextNoise(uint32_t& state) {
    // xorshift32
    uint32_t x = state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return (static_cast<float>(x & 0xFFFFu) / 32768.0f) - 1.0f;
}

void BuiltinSynth::triggerNoteOn(uint8_t ch, uint8_t note, uint8_t vel) {
    if (vel == 0) {
        triggerNoteOff(ch, note);
        return;
    }
    ch &= 0x0Fu;

    // Select free voice or steal oldest releasing / oldest active voice
    Voice* target = nullptr;
    for (auto& v : voices_) {
        if (!v.active) {
            target = &v;
            break;
        }
    }
    if (!target) {
        // Prefer stealing a releasing voice first
        uint64_t oldest_age = UINT64_MAX;
        for (auto& v : voices_) {
            if (v.env_stage == EnvStage::Release && v.age < oldest_age) {
                oldest_age = v.age;
                target = &v;
            }
        }
    }
    if (!target) {
        uint64_t oldest_age = UINT64_MAX;
        for (auto& v : voices_) {
            if (v.age < oldest_age) {
                oldest_age = v.age;
                target = &v;
            }
        }
    }

    int preset = (ch == 9) ? 5 : ((ch_state_[ch].program >= 0) ? ch_state_[ch].program : default_preset_);
    preset = std::clamp(preset, 0, kNumPresets - 1);

    Voice v{};
    v.active = true;
    v.held = true;
    v.sustained = false;
    v.channel = ch;
    v.note = note & 0x7Fu;
    v.velocity = static_cast<float>(vel) / 127.0f;
    v.preset = preset;
    v.age = ++voice_counter_;
    v.noise_state = 0x9E3779B9u ^ static_cast<uint32_t>(v.age * 2654435761u);

    double sr = static_cast<double>(sample_rate_);
    auto timeToMul = [sr](double seconds) -> float {
        if (seconds <= 0.0005) return 0.0f;
        return static_cast<float>(std::exp(-6.90775527898 / (seconds * sr))); // -60 dB in `seconds`
    };

    if (preset == 5) {
        // Drum voice
        v.is_drum = true;
        v.drum_note = note;
        v.drum_amp_env = 1.0f;
        v.drum_pitch_env = 1.0f;
        v.drum_noise_env = 1.0f;
        // Closed hat chokes open hat on same channel
        if (note == 42 || note == 44) {
            for (auto& ov : voices_) {
                if (ov.active && ov.is_drum && ov.channel == ch && ov.drum_note == 46) {
                    ov.active = false;
                }
            }
        }
    } else {
        v.is_drum = false;
        v.env_stage = EnvStage::Attack;
        v.env_level = 0.0f;

        switch (preset) {
            case 0: // Warm Poly Saw
                v.env_attack_inc = static_cast<float>(1.0 / (0.008 * sr));
                v.env_decay_mul = timeToMul(0.45);
                v.env_sustain = 0.65f;
                v.env_release_mul = timeToMul(0.28);
                v.base_cutoff_hz = 2800.0f;
                v.resonance = 0.25f;
                break;
            case 1: // FM Electric Piano
                v.env_attack_inc = static_cast<float>(1.0 / (0.003 * sr));
                v.env_decay_mul = timeToMul(1.6);
                v.env_sustain = 0.20f;
                v.env_release_mul = timeToMul(0.35);
                v.base_cutoff_hz = 6000.0f;
                v.resonance = 0.1f;
                break;
            case 2: // Analog Sub Bass
                v.env_attack_inc = static_cast<float>(1.0 / (0.004 * sr));
                v.env_decay_mul = timeToMul(0.25);
                v.env_sustain = 0.75f;
                v.env_release_mul = timeToMul(0.12);
                v.base_cutoff_hz = 950.0f;
                v.resonance = 0.35f;
                break;
            case 3: // Soft Stereo Pad
                v.env_attack_inc = static_cast<float>(1.0 / (0.25 * sr));
                v.env_decay_mul = timeToMul(0.8);
                v.env_sustain = 0.85f;
                v.env_release_mul = timeToMul(0.75);
                v.base_cutoff_hz = 2200.0f;
                v.resonance = 0.15f;
                break;
            case 4: // Bright Pluck Lead
            default:
                v.env_attack_inc = static_cast<float>(1.0 / (0.002 * sr));
                v.env_decay_mul = timeToMul(0.35);
                v.env_sustain = 0.30f;
                v.env_release_mul = timeToMul(0.18);
                v.base_cutoff_hz = 5200.0f;
                v.resonance = 0.30f;
                break;
        }
    }

    *target = v;
}

void BuiltinSynth::triggerNoteOff(uint8_t ch, uint8_t note) {
    ch &= 0x0Fu;
    bool sustain_on = ch_state_[ch].sustain;
    for (auto& v : voices_) {
        if (v.active && !v.is_drum && v.channel == ch && v.note == (note & 0x7Fu) && v.held) {
            v.held = false;
            if (sustain_on) {
                v.sustained = true;
            } else {
                v.env_stage = EnvStage::Release;
            }
        }
    }
}

void BuiltinSynth::releaseSustained(uint8_t ch) {
    ch &= 0x0Fu;
    for (auto& v : voices_) {
        if (v.active && !v.is_drum && v.channel == ch && v.sustained) {
            v.sustained = false;
            v.env_stage = EnvStage::Release;
        }
    }
}

void BuiltinSynth::handleMidiEvent(const MidiEvent& ev) {
    uint8_t ch = ev.channel & 0x0Fu;
    switch (ev.kind) {
        case MidiEventKind::NoteOn:
            triggerNoteOn(ch, ev.data1, ev.data2);
            break;
        case MidiEventKind::NoteOff:
            triggerNoteOff(ch, ev.data1);
            break;
        case MidiEventKind::PitchBend: {
            float norm = static_cast<float>(ev.pitchBendValue()) / 8192.0f;
            ch_state_[ch].pitch_bend_st = norm * 2.0f; // +/- 2 semitones
            break;
        }
        case MidiEventKind::ProgramChange: {
            ch_state_[ch].program = static_cast<int>(ev.data1) % (kNumPresets - 1);
            break;
        }
        case MidiEventKind::ControlChange: {
            uint8_t cc = ev.data1 & 0x7Fu;
            uint8_t val = ev.data2 & 0x7Fu;
            if (cc == 1) {
                ch_state_[ch].mod_wheel = static_cast<float>(val) / 127.0f;
            } else if (cc == 7) {
                ch_state_[ch].volume = static_cast<float>(val) / 127.0f;
            } else if (cc == 10) {
                ch_state_[ch].pan = (static_cast<float>(val) - 64.0f) / 63.0f;
                ch_state_[ch].pan = std::clamp(ch_state_[ch].pan, -1.0f, 1.0f);
            } else if (cc == 11) {
                ch_state_[ch].expression = static_cast<float>(val) / 127.0f;
            } else if (cc == 64) {
                bool on = (val >= 64);
                ch_state_[ch].sustain = on;
                if (!on) releaseSustained(ch);
            } else if (cc == 74) {
                ch_state_[ch].brightness = static_cast<float>(val) / 127.0f;
            } else if (cc == 120) {
                // All Sound Off
                for (auto& v : voices_) {
                    if (v.channel == ch) v.active = false;
                }
            } else if (cc == 121) {
                // Reset All Controllers
                ch_state_[ch] = ChannelState{};
            } else if (cc == 123) {
                // All Notes Off
                ch_state_[ch].sustain = false;
                for (auto& v : voices_) {
                    if (v.active && !v.is_drum && v.channel == ch) {
                        v.held = false;
                        v.sustained = false;
                        v.env_stage = EnvStage::Release;
                    }
                }
            }
            break;
        }
        default:
            break;
    }
}

void BuiltinSynth::renderSubBlock(AudioBuffer& out, uint32_t start_frame, uint32_t count) {
    if (count == 0) return;
    double sr = static_cast<double>(sample_rate_);
    double inv_sr = 1.0 / sr;
    float* out_l = out.channels[0].data() + start_frame;
    float* out_r = out.channels[1].data() + start_frame;

    for (auto& v : voices_) {
        if (!v.active) continue;
        const auto& cs = ch_state_[v.channel];
        float ch_gain = cs.volume * cs.expression * v.velocity * 0.28f;
        float pan_angle = (cs.pan + 1.0f) * 0.25f * static_cast<float>(kPi);
        float gain_l = ch_gain * std::cos(pan_angle);
        float gain_r = ch_gain * std::sin(pan_angle);

        if (v.is_drum) {
            // Synthesized drum voice
            uint8_t n = v.drum_note;
            bool is_kick  = (n == 35 || n == 36);
            bool is_snare = (n == 38 || n == 40);
            bool is_clap  = (n == 39);
            bool is_ch    = (n == 42 || n == 44);
            bool is_oh    = (n == 46);
            float amp_decay = is_kick ? std::exp(-1.0f / (0.14f * static_cast<float>(sr)))
                            : is_ch   ? std::exp(-1.0f / (0.025f * static_cast<float>(sr)))
                            : is_oh   ? std::exp(-1.0f / (0.18f * static_cast<float>(sr)))
                            :           std::exp(-1.0f / (0.09f * static_cast<float>(sr)));
            float pitch_decay = std::exp(-1.0f / (0.018f * static_cast<float>(sr)));
            float noise_decay = is_snare ? std::exp(-1.0f / (0.08f * static_cast<float>(sr)))
                              : is_clap  ? std::exp(-1.0f / (0.06f * static_cast<float>(sr)))
                              :            amp_decay;

            for (uint32_t i = 0; i < count; ++i) {
                float s = 0.0f;
                float nz = nextNoise(v.noise_state);
                float hp_nz = nz - v.drum_hp_prev;
                v.drum_hp_prev = nz * 0.85f;

                if (is_kick) {
                    double freq = 48.0 + 165.0 * static_cast<double>(v.drum_pitch_env);
                    v.phase1 += freq * inv_sr;
                    if (v.phase1 >= 1.0) v.phase1 -= 1.0;
                    float body = static_cast<float>(std::sin(kTwoPi * v.phase1));
                    float click = nz * v.drum_pitch_env * v.drum_pitch_env * 0.45f;
                    s = std::tanh((body + click) * 1.4f) * v.drum_amp_env * 1.4f;
                } else if (is_snare || is_clap) {
                    double freq = is_snare ? (185.0 + 80.0 * static_cast<double>(v.drum_pitch_env)) : 240.0;
                    v.phase1 += freq * inv_sr;
                    if (v.phase1 >= 1.0) v.phase1 -= 1.0;
                    float tone = is_snare ? static_cast<float>(std::sin(kTwoPi * v.phase1)) * v.drum_amp_env * 0.65f : 0.0f;
                    s = (tone + hp_nz * v.drum_noise_env * 0.85f);
                } else if (is_ch || is_oh) {
                    // Metallic + high-passed noise hat
                    v.phase1 += 3110.0 * inv_sr;
                    v.phase2 += 4620.0 * inv_sr;
                    if (v.phase1 >= 1.0) v.phase1 -= 1.0;
                    if (v.phase2 >= 1.0) v.phase2 -= 1.0;
                    float metal = ((v.phase1 < 0.5 ? 1.0f : -1.0f) * (v.phase2 < 0.5 ? 1.0f : -1.0f)) * 0.35f;
                    s = (hp_nz * 0.65f + metal) * v.drum_amp_env * 0.75f;
                } else {
                    // Tom / percussive pitch drop
                    double base = 90.0 + static_cast<double>(n % 12) * 18.0;
                    double freq = base + base * 1.1 * static_cast<double>(v.drum_pitch_env);
                    v.phase1 += freq * inv_sr;
                    if (v.phase1 >= 1.0) v.phase1 -= 1.0;
                    s = static_cast<float>(std::sin(kTwoPi * v.phase1)) * v.drum_amp_env;
                }

                out_l[i] += s * gain_l * 1.3f;
                out_r[i] += s * gain_r * 1.3f;

                v.drum_amp_env *= amp_decay;
                v.drum_pitch_env *= pitch_decay;
                v.drum_noise_env *= noise_decay;
                if (v.drum_amp_env < 1e-4f && v.drum_noise_env < 1e-4f) {
                    v.active = false;
                    break;
                }
            }
            continue;
        }

        // Melodic voice
        double base_note = static_cast<double>(v.note) + static_cast<double>(cs.pitch_bend_st);
        float cutoff = v.base_cutoff_hz * (0.4f + 1.8f * cs.brightness);
        cutoff = std::clamp(cutoff, 80.0f, static_cast<float>(sr * 0.42));
        float g = std::tan(static_cast<float>(kPi) * cutoff * static_cast<float>(inv_sr));
        float k_damp = 2.0f - 1.8f * v.resonance;
        float a1 = 1.0f / (1.0f + g * (g + k_damp));
        float a2 = g * a1;
        float a3 = g * a2;

        for (uint32_t i = 0; i < count; ++i) {
            // Envelope update
            switch (v.env_stage) {
                case EnvStage::Attack:
                    v.env_level += v.env_attack_inc;
                    if (v.env_level >= 1.0f) {
                        v.env_level = 1.0f;
                        v.env_stage = EnvStage::Decay;
                    }
                    break;
                case EnvStage::Decay:
                    v.env_level = v.env_sustain + (v.env_level - v.env_sustain) * v.env_decay_mul;
                    if (std::fabs(v.env_level - v.env_sustain) < 1e-4f) {
                        v.env_level = v.env_sustain;
                        v.env_stage = EnvStage::Sustain;
                    }
                    break;
                case EnvStage::Sustain:
                    break;
                case EnvStage::Release:
                    v.env_level *= v.env_release_mul;
                    if (v.env_level < 1e-4f) {
                        v.env_level = 0.0f;
                        v.env_stage = EnvStage::Idle;
                        v.active = false;
                    }
                    break;
                case EnvStage::Idle:
                    v.active = false;
                    break;
            }
            if (!v.active) break;

            // Vibrato LFO (5.5 Hz)
            double vib_st = 0.0;
            if (cs.mod_wheel > 0.001f) {
                v.lfo_phase += 5.5 * inv_sr;
                if (v.lfo_phase >= 1.0) v.lfo_phase -= 1.0;
                vib_st = 0.35 * static_cast<double>(cs.mod_wheel) * std::sin(kTwoPi * v.lfo_phase);
            }

            double freq = static_cast<double>(midiNoteToHz(base_note + vib_st));
            double dt1 = freq * inv_sr;
            double detune = (v.preset == 3) ? 1.0055 : (v.preset == 0 ? 1.003 : 0.5); // sub-oct for bass
            double dt2 = (v.preset == 1) ? (freq * 2.0 * inv_sr) : (freq * detune * inv_sr);

            v.phase1 += dt1;
            if (v.phase1 >= 1.0) v.phase1 -= 1.0;
            v.phase2 += dt2;
            if (v.phase2 >= 1.0) v.phase2 -= 1.0;

            float sig_l = 0.0f;
            float sig_r = 0.0f;

            if (v.preset == 1) {
                // 2-op FM Electric Piano
                float mod_idx = 1.8f * v.env_level * v.velocity;
                float mod = static_cast<float>(std::sin(kTwoPi * v.phase2)) * mod_idx;
                float carrier = static_cast<float>(std::sin(kTwoPi * v.phase1 + mod));
                sig_l = carrier;
                sig_r = carrier;
            } else if (v.preset == 2) {
                // Analog Sub Bass: PolyBLEP saw + sub sine
                float saw = static_cast<float>(2.0 * v.phase1 - 1.0) - polyBlep(v.phase1, dt1);
                float sub = static_cast<float>(std::sin(kTwoPi * v.phase2));
                float raw = saw * 0.65f + sub * 0.55f;
                // TPT SVF lowpass
                float v3 = raw - v.svf_ic2;
                float v1 = a1 * v.svf_ic1 + a2 * v3;
                float v2 = v.svf_ic2 + a2 * v.svf_ic1 + a3 * v3;
                v.svf_ic1 = 2.0f * v1 - v.svf_ic1;
                v.svf_ic2 = 2.0f * v2 - v.svf_ic2;
                sig_l = v2;
                sig_r = v2;
            } else {
                // Detuned PolyBLEP Saw + SVF lowpass (presets 0, 3, 4)
                float saw1 = static_cast<float>(2.0 * v.phase1 - 1.0) - polyBlep(v.phase1, dt1);
                float saw2 = static_cast<float>(2.0 * v.phase2 - 1.0) - polyBlep(v.phase2, dt2);
                float mono_raw = 0.5f * (saw1 + saw2);
                float v3 = mono_raw - v.svf_ic2;
                float v1 = a1 * v.svf_ic1 + a2 * v3;
                float v2 = v.svf_ic2 + a2 * v.svf_ic1 + a3 * v3;
                v.svf_ic1 = 2.0f * v1 - v.svf_ic1;
                v.svf_ic2 = 2.0f * v2 - v.svf_ic2;
                // Subtle stereo spread from detuned pair
                float spread = (v.preset == 3) ? 0.25f : 0.12f;
                float side = (saw1 - saw2) * spread;
                sig_l = v2 + side;
                sig_r = v2 - side;
            }

            out_l[i] += sig_l * v.env_level * gain_l;
            out_r[i] += sig_r * v.env_level * gain_r;
        }
    }
}

void BuiltinSynth::processBlock(const std::vector<ScheduledMidiEvent>& events,
                                AudioBuffer& out_buffer,
                                uint32_t num_frames) {
    if (out_buffer.numChannels() < 2 || out_buffer.numFrames() < num_frames) {
        out_buffer.allocate(2, num_frames, sample_rate_, ChannelLayout::Stereo, kMaskStereo);
    }
    std::fill(out_buffer.channels[0].begin(), out_buffer.channels[0].begin() + num_frames, 0.0f);
    std::fill(out_buffer.channels[1].begin(), out_buffer.channels[1].begin() + num_frames, 0.0f);

    uint32_t cursor = 0;
    for (const auto& se : events) {
        uint32_t offset = std::min(se.sample_offset, num_frames);
        if (offset > cursor) {
            renderSubBlock(out_buffer, cursor, offset - cursor);
            cursor = offset;
        }
        handleMidiEvent(se.event);
    }
    if (cursor < num_frames) {
        renderSubBlock(out_buffer, cursor, num_frames - cursor);
    }
}

} // namespace ethdaw
