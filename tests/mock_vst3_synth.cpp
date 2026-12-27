#include "vst3/vst3_abi.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#if !defined(_WIN32)
#include <unistd.h>
#endif

#if defined(_WIN32)
    #define ETH_VST3_EXPORT extern "C" __declspec(dllexport)
#else
    #define ETH_VST3_EXPORT extern "C" __attribute__((visibility("default")))
#endif

using namespace ethdaw::vst3;

namespace {

constexpr double kTwoPi = 6.28318530717958647692;

// Unique Class ID for EarthTestSynth
constexpr FUID kEarthTestSynthCID{0x45544831u, 0x53594E54u, 0x48523100u, 0x20261227u};

enum ParamIds : ParamID {
    kParamGain      = 0,
    kParamHarmonic  = 1,
    kParamTranspose = 2,
    kParamPitchBend = 3,
    kNumParams      = 4
};

class EarthTestPlugView final : public IPlugView,
                                public ITimerHandler,
                                public IEventHandler {
public:
    EarthTestPlugView() = default;
    ~EarthTestPlugView() {
        cleanupRunLoop();
    }

    // ---- FUnknown ----
    tresult ETH_VST3_API queryInterface(const TUID _iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (uidEqual(_iid, kFUnknownIID.data) || uidEqual(_iid, kIPlugViewIID.data)) {
            addRef();
            *obj = static_cast<IPlugView*>(this);
            return kResultOk;
        }
        if (uidEqual(_iid, kITimerHandlerIID.data)) {
            addRef();
            *obj = static_cast<ITimerHandler*>(this);
            return kResultOk;
        }
        if (uidEqual(_iid, kIEventHandlerIID.data)) {
            addRef();
            *obj = static_cast<IEventHandler*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }

    uint32 ETH_VST3_API addRef() override { return ++ref_count_; }
    uint32 ETH_VST3_API release() override {
        uint32 r = --ref_count_;
        if (r == 0) delete this;
        return r;
    }

    // ---- IPlugView ----
    tresult ETH_VST3_API isPlatformTypeSupported(FIDString type) override {
        if (!type) return kInvalidArgument;
#if defined(_WIN32)
        return (std::strcmp(type, kPlatformTypeHWND) == 0) ? kResultTrue : kResultFalse;
#else
        return (std::strcmp(type, kPlatformTypeX11EmbedWindowID) == 0) ? kResultTrue : kResultFalse;
#endif
    }

    tresult ETH_VST3_API attached(void* parent, FIDString type) override {
        if (isPlatformTypeSupported(type) != kResultTrue) return kResultFalse;
        parent_window_ = parent;
        attached_ = true;
        timer_ticks_ = 0;

        if (run_loop_) {
            // Register a 15ms timer via Linux::IRunLoop
            if (run_loop_->registerTimer(static_cast<ITimerHandler*>(this), 15) == kResultOk) {
                timer_registered_ = true;
            }
#if !defined(_WIN32)
            // Create a real POSIX pipe and register the read end via IRunLoop::registerEventHandler
            if (::pipe(pipe_fds_) == 0) {
                if (run_loop_->registerEventHandler(static_cast<IEventHandler*>(this), pipe_fds_[0]) == kResultOk) {
                    fd_registered_ = true;
                    const char sig = 'X';
                    ssize_t w = ::write(pipe_fds_[1], &sig, 1);
                    (void)w;
                }
            }
#endif
        }
        return kResultOk;
    }

    tresult ETH_VST3_API removed() override {
        cleanupRunLoop();
        attached_ = false;
        parent_window_ = nullptr;
        return kResultOk;
    }

    tresult ETH_VST3_API onWheel(float) override { return kResultOk; }
    tresult ETH_VST3_API onKeyDown(char16, int16, int16) override { return kResultOk; }
    tresult ETH_VST3_API onKeyUp(char16, int16, int16) override { return kResultOk; }

    tresult ETH_VST3_API getSize(ViewRect* size) override {
        if (!size) return kInvalidArgument;
        *size = rect_;
        return kResultOk;
    }

    tresult ETH_VST3_API onSize(ViewRect* newSize) override {
        if (!newSize) return kInvalidArgument;
        rect_ = *newSize;
        return kResultOk;
    }

    tresult ETH_VST3_API onFocus(TBool) override { return kResultOk; }

    tresult ETH_VST3_API setFrame(IPlugFrame* frame) override {
        if (run_loop_) {
            cleanupRunLoop();
            run_loop_->release();
            run_loop_ = nullptr;
        }
        frame_ = frame;
        if (frame_) {
            void* rl = nullptr;
            if (frame_->queryInterface(kIRunLoopIID.data, &rl) == kResultOk && rl) {
                run_loop_ = static_cast<IRunLoop*>(rl);
            }
        }
        return kResultOk;
    }

    tresult ETH_VST3_API canResize() override { return kResultTrue; }

    tresult ETH_VST3_API checkSizeConstraint(ViewRect* rect) override {
        if (!rect) return kInvalidArgument;
        int32 w = std::clamp<int32>(rect->right - rect->left, 320, 1280);
        int32 h = std::clamp<int32>(rect->bottom - rect->top, 200, 900);
        rect->right = rect->left + w;
        rect->bottom = rect->top + h;
        return kResultOk;
    }

    // ---- ITimerHandler ----
    void ETH_VST3_API onTimer() override {
        ++timer_ticks_;
        // On tick #2, request a plugin-initiated resize from 480x300 -> 560x340
        if (timer_ticks_ == 2 && frame_ && attached_) {
            ViewRect target{0, 0, 560, 340};
            frame_->resizeView(this, &target);
        }
    }

    // ---- IEventHandler ----
    void ETH_VST3_API onFDIsSet(FileDescriptor fd) override {
#if !defined(_WIN32)
        char buf[16]{};
        ssize_t n = ::read(fd, buf, sizeof(buf));
        (void)n;
#else
        (void)fd;
#endif
    }

private:
    std::atomic<uint32> ref_count_{1};
    IPlugFrame* frame_ = nullptr;
    IRunLoop* run_loop_ = nullptr;
    void* parent_window_ = nullptr;
    bool attached_ = false;
    bool timer_registered_ = false;
    bool fd_registered_ = false;
    int timer_ticks_ = 0;
    ViewRect rect_{0, 0, 480, 300};
#if !defined(_WIN32)
    int pipe_fds_[2] = {-1, -1};
#endif

    void cleanupRunLoop() {
        if (run_loop_) {
            if (timer_registered_) {
                run_loop_->unregisterTimer(static_cast<ITimerHandler*>(this));
                timer_registered_ = false;
            }
            if (fd_registered_) {
                run_loop_->unregisterEventHandler(static_cast<IEventHandler*>(this));
                fd_registered_ = false;
            }
        }
#if !defined(_WIN32)
        if (pipe_fds_[0] >= 0) { ::close(pipe_fds_[0]); pipe_fds_[0] = -1; }
        if (pipe_fds_[1] >= 0) { ::close(pipe_fds_[1]); pipe_fds_[1] = -1; }
#endif
    }
};

class EarthTestSynth final : public IComponent,
                             public IAudioProcessor,
                             public IEditController,
                             public IMidiMapping {
public:
    EarthTestSynth() {
        params_[kParamGain]      = 0.8; // 80%
        params_[kParamHarmonic]  = 0.0; // Pure sine
        params_[kParamTranspose] = 0.5; // 0 semitones (-12..+12)
        params_[kParamPitchBend] = 0.5; // 0 semitones (-2..+2)
    }

    // ---- FUnknown ----
    tresult ETH_VST3_API queryInterface(const TUID _iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (uidEqual(_iid, kFUnknownIID.data) ||
            uidEqual(_iid, kIPluginBaseIID.data) ||
            uidEqual(_iid, kIComponentIID.data)) {
            addRef();
            *obj = static_cast<IComponent*>(this);
            return kResultOk;
        }
        if (uidEqual(_iid, kIAudioProcessorIID.data)) {
            addRef();
            *obj = static_cast<IAudioProcessor*>(this);
            return kResultOk;
        }
        if (uidEqual(_iid, kIEditControllerIID.data)) {
            addRef();
            *obj = static_cast<IEditController*>(this);
            return kResultOk;
        }
        if (uidEqual(_iid, kIMidiMappingIID.data)) {
            addRef();
            *obj = static_cast<IMidiMapping*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }

    uint32 ETH_VST3_API addRef() override { return ++ref_count_; }
    uint32 ETH_VST3_API release() override {
        uint32 r = --ref_count_;
        if (r == 0) delete this;
        return r;
    }

    // ---- IPluginBase ----
    tresult ETH_VST3_API initialize(FUnknown*) override {
        resetVoices();
        return kResultOk;
    }

    tresult ETH_VST3_API terminate() override {
        resetVoices();
        return kResultOk;
    }

    // ---- IComponent ----
    tresult ETH_VST3_API getControllerClassId(TUID classId) override {
        std::memcpy(classId, kEarthTestSynthCID.data, 16);
        return kResultOk;
    }

    tresult ETH_VST3_API setIoMode(int32) override { return kResultOk; }

    int32 ETH_VST3_API getBusCount(int32 type, int32 dir) override {
        if (type == kAudio && dir == kOutput) return 1;
        if (type == kEvent && dir == kInput)  return 1;
        return 0;
    }

    tresult ETH_VST3_API getBusInfo(int32 type, int32 dir, int32 index, BusInfo& bus) override {
        if (index != 0) return kInvalidArgument;
        bus = BusInfo{};
        if (type == kAudio && dir == kOutput) {
            bus.mediaType = kAudio;
            bus.direction = kOutput;
            bus.channelCount = 2;
            utf8ToUtf16("Stereo Out", bus.name, 128);
            bus.busType = kMain;
            bus.flags = 1;
            return kResultOk;
        }
        if (type == kEvent && dir == kInput) {
            bus.mediaType = kEvent;
            bus.direction = kInput;
            bus.channelCount = 16;
            utf8ToUtf16("Event In", bus.name, 128);
            bus.busType = kMain;
            bus.flags = 1;
            return kResultOk;
        }
        return kInvalidArgument;
    }

    tresult ETH_VST3_API getRoutingInfo(RoutingInfo&, RoutingInfo&) override { return kNotImplemented; }
    tresult ETH_VST3_API activateBus(int32, int32, int32, TBool) override { return kResultOk; }
    tresult ETH_VST3_API setActive(TBool state) override {
        if (!state) resetVoices();
        return kResultOk;
    }

    tresult ETH_VST3_API setState(IBStream* state) override {
        if (!state) return kInvalidArgument;
        char magic[8]{};
        int32 nread = 0;
        if (state->read(magic, 8, &nread) != kResultOk || nread != 8 || std::memcmp(magic, "ETHSYN01", 8) != 0) {
            return kResultFalse;
        }
        double vals[kNumParams]{};
        if (state->read(vals, sizeof(vals), &nread) != kResultOk || nread != static_cast<int32>(sizeof(vals))) {
            return kResultFalse;
        }
        for (ParamID i = 0; i < kNumParams; ++i) {
            params_[i] = std::clamp(vals[i], 0.0, 1.0);
        }
        return kResultOk;
    }

    tresult ETH_VST3_API getState(IBStream* state) override {
        if (!state) return kInvalidArgument;
        const char magic[8] = {'E', 'T', 'H', 'S', 'Y', 'N', '0', '1'};
        int32 nwr = 0;
        if (state->write(const_cast<char*>(magic), 8, &nwr) != kResultOk || nwr != 8) {
            return kInternalError;
        }
        double vals[kNumParams]{};
        for (ParamID i = 0; i < kNumParams; ++i) vals[i] = params_[i];
        if (state->write(vals, sizeof(vals), &nwr) != kResultOk || nwr != static_cast<int32>(sizeof(vals))) {
            return kInternalError;
        }
        return kResultOk;
    }

    // ---- IAudioProcessor ----
    tresult ETH_VST3_API setBusArrangements(SpeakerArrangement*, int32 numIns,
                                            SpeakerArrangement* outputs, int32 numOuts) override {
        if (numIns == 0 && numOuts == 1 && outputs && outputs[0] == kArrStereo) {
            return kResultOk;
        }
        return kResultFalse;
    }

    tresult ETH_VST3_API getBusArrangement(int32 dir, int32 index, SpeakerArrangement& arr) override {
        if (dir == kOutput && index == 0) {
            arr = kArrStereo;
            return kResultOk;
        }
        return kInvalidArgument;
    }

    tresult ETH_VST3_API canProcessSampleSize(int32 symbolicSampleSize) override {
        return (symbolicSampleSize == kSample32) ? kResultTrue : kResultFalse;
    }

    uint32 ETH_VST3_API getLatencySamples() override { return 0; }

    tresult ETH_VST3_API setupProcessing(ProcessSetup& setup) override {
        sample_rate_ = (setup.sampleRate > 0.0) ? setup.sampleRate : 48000.0;
        offline_mode_ = (setup.processMode == kOffline);
        resetVoices();
        return kResultOk;
    }

    tresult ETH_VST3_API setProcessing(TBool state) override {
        if (!state) resetVoices();
        return kResultOk;
    }

    tresult ETH_VST3_API process(ProcessData& data) override {
        // 1. Apply incoming parameter changes
        if (data.inputParameterChanges) {
            int32 pcount = data.inputParameterChanges->getParameterCount();
            for (int32 i = 0; i < pcount; ++i) {
                IParamValueQueue* q = data.inputParameterChanges->getParameterData(i);
                if (!q) continue;
                ParamID pid = q->getParameterId();
                int32 pts = q->getPointCount();
                if (pid < kNumParams && pts > 0) {
                    int32 off = 0;
                    ParamValue val = 0.0;
                    if (q->getPoint(pts - 1, off, val) == kResultOk) {
                        params_[pid] = std::clamp(val, 0.0, 1.0);
                    }
                }
            }
        }

        if (data.numSamples <= 0 || data.numOutputs < 1 || !data.outputs ||
            data.outputs[0].numChannels < 2 || !data.outputs[0].channelBuffers32) {
            return kResultOk;
        }

        float* out_l = data.outputs[0].channelBuffers32[0];
        float* out_r = data.outputs[0].channelBuffers32[1];
        std::fill(out_l, out_l + data.numSamples, 0.0f);
        std::fill(out_r, out_r + data.numSamples, 0.0f);

        // Collect & render with sample-accurate event slicing
        int32 num_ev = data.inputEvents ? data.inputEvents->getEventCount() : 0;
        int32 ev_idx = 0;
        int32 cursor = 0;

        while (cursor < data.numSamples) {
            int32 next_stop = data.numSamples;
            if (ev_idx < num_ev) {
                Event ev{};
                if (data.inputEvents->getEvent(ev_idx, ev) == kResultOk) {
                    int32 off = std::clamp(ev.sampleOffset, cursor, data.numSamples);
                    next_stop = off;
                }
            }

            if (next_stop > cursor) {
                renderSpan(out_l + cursor, out_r + cursor, next_stop - cursor);
                cursor = next_stop;
            }

            while (ev_idx < num_ev) {
                Event ev{};
                if (data.inputEvents->getEvent(ev_idx, ev) != kResultOk) {
                    ++ev_idx;
                    continue;
                }
                int32 off = std::clamp(ev.sampleOffset, 0, data.numSamples);
                if (off > cursor) break;
                handleEvent(ev);
                ++ev_idx;
            }
        }
        return kResultOk;
    }

    uint32 ETH_VST3_API getTailSamples() override { return 0; }

    // ---- IEditController ----
    tresult ETH_VST3_API setComponentState(IBStream* state) override {
        return setState(state);
    }

    int32 ETH_VST3_API getParameterCount() override { return kNumParams; }

    tresult ETH_VST3_API getParameterInfo(int32 paramIndex, ParameterInfo& info) override {
        info = ParameterInfo{};
        info.flags = ParameterInfo::kCanAutomate;
        switch (paramIndex) {
            case kParamGain:
                info.id = kParamGain;
                utf8ToUtf16("Output Gain", info.title, 128);
                utf8ToUtf16("Gain", info.shortTitle, 128);
                utf8ToUtf16("%", info.units, 128);
                info.defaultNormalizedValue = 0.8;
                return kResultOk;
            case kParamHarmonic:
                info.id = kParamHarmonic;
                utf8ToUtf16("2nd Harmonic (CC74)", info.title, 128);
                utf8ToUtf16("Harm", info.shortTitle, 128);
                utf8ToUtf16("%", info.units, 128);
                info.defaultNormalizedValue = 0.0;
                return kResultOk;
            case kParamTranspose:
                info.id = kParamTranspose;
                utf8ToUtf16("Transpose", info.title, 128);
                utf8ToUtf16("Trans", info.shortTitle, 128);
                utf8ToUtf16("st", info.units, 128);
                info.stepCount = 24;
                info.defaultNormalizedValue = 0.5;
                return kResultOk;
            case kParamPitchBend:
                info.id = kParamPitchBend;
                utf8ToUtf16("Pitch Bend", info.title, 128);
                utf8ToUtf16("Bend", info.shortTitle, 128);
                utf8ToUtf16("st", info.units, 128);
                info.defaultNormalizedValue = 0.5;
                return kResultOk;
            default:
                return kInvalidArgument;
        }
    }

    tresult ETH_VST3_API getParamStringByValue(ParamID id, ParamValue valueNormalized, String128 string) override {
        char buf[64]{};
        double v = std::clamp(valueNormalized, 0.0, 1.0);
        if (id == kParamGain || id == kParamHarmonic) {
            std::snprintf(buf, sizeof(buf), "%.1f %%", v * 100.0);
        } else if (id == kParamTranspose) {
            int st = static_cast<int>(std::llround((v - 0.5) * 24.0));
            std::snprintf(buf, sizeof(buf), "%+d st", st);
        } else if (id == kParamPitchBend) {
            double st = (v - 0.5) * 4.0;
            std::snprintf(buf, sizeof(buf), "%+.2f st", st);
        } else {
            return kInvalidArgument;
        }
        utf8ToUtf16(buf, string, 128);
        return kResultOk;
    }

    tresult ETH_VST3_API getParamValueByString(ParamID, TChar*, ParamValue&) override { return kNotImplemented; }

    ParamValue ETH_VST3_API normalizedParamToPlain(ParamID id, ParamValue v) override {
        if (id == kParamTranspose) return std::round((v - 0.5) * 24.0);
        if (id == kParamPitchBend) return (v - 0.5) * 4.0;
        return v * 100.0;
    }

    ParamValue ETH_VST3_API plainParamToNormalized(ParamID id, ParamValue p) override {
        if (id == kParamTranspose) return std::clamp(p / 24.0 + 0.5, 0.0, 1.0);
        if (id == kParamPitchBend) return std::clamp(p / 4.0 + 0.5, 0.0, 1.0);
        return std::clamp(p / 100.0, 0.0, 1.0);
    }

    ParamValue ETH_VST3_API getParamNormalized(ParamID id) override {
        return (id < kNumParams) ? params_[id] : 0.0;
    }

    tresult ETH_VST3_API setParamNormalized(ParamID id, ParamValue value) override {
        if (id >= kNumParams) return kInvalidArgument;
        params_[id] = std::clamp(value, 0.0, 1.0);
        return kResultOk;
    }

    tresult ETH_VST3_API setComponentHandler(IComponentHandler* handler) override {
        handler_ = handler;
        return kResultOk;
    }

    IPlugView* ETH_VST3_API createView(FIDString name) override {
        if (!name || std::strcmp(name, "editor") == 0) {
            return new EarthTestPlugView();
        }
        return nullptr;
    }

    // ---- IMidiMapping ----
    tresult ETH_VST3_API getMidiControllerAssignment(int32 busIndex, int16,
                                                     CtrlNumber midiControllerNumber,
                                                     ParamID& id) override {
        if (busIndex != 0) return kResultFalse;
        if (midiControllerNumber == 74) {
            id = kParamHarmonic;
            return kResultOk;
        }
        if (midiControllerNumber == kCtrlPitchBend) {
            id = kParamPitchBend;
            return kResultOk;
        }
        return kResultFalse;
    }

private:
    struct Voice {
        bool active = false;
        int16 pitch = 60;
        float velocity = 0.0f;
        double phase = 0.0;
    };

    std::atomic<uint32> ref_count_{1};
    double sample_rate_ = 48000.0;
    bool offline_mode_ = false;
    IComponentHandler* handler_ = nullptr;
    std::array<double, kNumParams> params_{};
    std::array<Voice, 16> voices_{};

    void resetVoices() {
        for (auto& v : voices_) v = Voice{};
    }

    void handleEvent(const Event& ev) {
        if (ev.type == Event::kNoteOnEvent && ev.noteOn.velocity > 0.0f) {
            Voice* slot = nullptr;
            for (auto& v : voices_) {
                if (!v.active) { slot = &v; break; }
            }
            if (!slot) slot = &voices_[0];
            slot->active = true;
            slot->pitch = ev.noteOn.pitch;
            slot->velocity = ev.noteOn.velocity;
            slot->phase = 0.0;
        } else if (ev.type == Event::kNoteOffEvent ||
                   (ev.type == Event::kNoteOnEvent && ev.noteOn.velocity <= 0.0f)) {
            int16 p = (ev.type == Event::kNoteOffEvent) ? ev.noteOff.pitch : ev.noteOn.pitch;
            for (auto& v : voices_) {
                if (v.active && v.pitch == p) v.active = false;
            }
        }
    }

    void renderSpan(float* out_l, float* out_r, int32 count) {
        double gain = params_[kParamGain] * 0.5;
        double harm = params_[kParamHarmonic];
        double trans_st = std::round((params_[kParamTranspose] - 0.5) * 24.0);
        double bend_st  = (params_[kParamPitchBend] - 0.5) * 4.0;
        double inv_sr = 1.0 / sample_rate_;

        for (auto& v : voices_) {
            if (!v.active) continue;
            double note = static_cast<double>(v.pitch) + trans_st + bend_st;
            double freq = 440.0 * std::pow(2.0, (note - 69.0) / 12.0);
            double dphase = freq * inv_sr;
            double amp = gain * static_cast<double>(v.velocity);

            for (int32 i = 0; i < count; ++i) {
                double s1 = std::sin(kTwoPi * v.phase);
                double s2 = std::sin(kTwoPi * 2.0 * v.phase);
                float sample = static_cast<float>(amp * (s1 + harm * 0.65 * s2));
                out_l[i] += sample;
                out_r[i] += sample;
                v.phase += dphase;
                if (v.phase >= 1.0) v.phase -= 1.0;
            }
        }
    }
};

class EarthTestFactory final : public IPluginFactory2 {
public:
    tresult ETH_VST3_API queryInterface(const TUID _iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (uidEqual(_iid, kFUnknownIID.data) ||
            uidEqual(_iid, kIPluginFactoryIID.data) ||
            uidEqual(_iid, kIPluginFactory2IID.data)) {
            addRef();
            *obj = static_cast<IPluginFactory2*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }

    uint32 ETH_VST3_API addRef() override { return ++ref_count_; }
    uint32 ETH_VST3_API release() override {
        uint32 r = --ref_count_;
        if (r == 0) delete this;
        return r;
    }

    tresult ETH_VST3_API getFactoryInfo(PFactoryInfo* info) override {
        if (!info) return kInvalidArgument;
        *info = PFactoryInfo{};
        std::strncpy(info->vendor, "Earth Audio Lab", PFactoryInfo::kNameSize - 1);
        std::strncpy(info->url, "https://example.invalid/ethdaw", PFactoryInfo::kURLSize - 1);
        std::strncpy(info->email, "dev@example.invalid", PFactoryInfo::kEmailSize - 1);
        return kResultOk;
    }

    int32 ETH_VST3_API countClasses() override { return 1; }

    tresult ETH_VST3_API getClassInfo(int32 index, PClassInfo* info) override {
        if (index != 0 || !info) return kInvalidArgument;
        *info = PClassInfo{};
        std::memcpy(info->cid, kEarthTestSynthCID.data, 16);
        info->cardinality = 0x7FFFFFFF;
        std::strncpy(info->category, "Audio Module Class", PClassInfo::kCategorySize - 1);
        std::strncpy(info->name, "EarthTestSynth", PClassInfo::kNameSize - 1);
        return kResultOk;
    }

    tresult ETH_VST3_API getClassInfo2(int32 index, PClassInfo2* info) override {
        if (index != 0 || !info) return kInvalidArgument;
        *info = PClassInfo2{};
        std::memcpy(info->cid, kEarthTestSynthCID.data, 16);
        info->cardinality = 0x7FFFFFFF;
        std::strncpy(info->category, "Audio Module Class", PClassInfo2::kCategorySize - 1);
        std::strncpy(info->name, "EarthTestSynth", PClassInfo2::kNameSize - 1);
        std::strncpy(info->subCategories, "Instrument|Synth", PClassInfo2::kSubCategoriesSize - 1);
        std::strncpy(info->vendor, "Earth Audio Lab", PClassInfo2::kVendorSize - 1);
        std::strncpy(info->version, "1.0.0", PClassInfo2::kVersionSize - 1);
        std::strncpy(info->sdkVersion, "VST 3.7.8", PClassInfo2::kVersionSize - 1);
        return kResultOk;
    }

    tresult ETH_VST3_API createInstance(FIDString cid, FIDString _iid, void** obj) override {
        if (!cid || !_iid || !obj) return kInvalidArgument;
        *obj = nullptr;
        if (!uidEqual(cid, kEarthTestSynthCID.data)) return kNoInterface;
        auto* inst = new EarthTestSynth();
        tresult res = inst->queryInterface(_iid, obj);
        inst->release();
        return res;
    }

private:
    std::atomic<uint32> ref_count_{1};
};

} // namespace

ETH_VST3_EXPORT IPluginFactory* ETH_VST3_API GetPluginFactory() {
    return new EarthTestFactory();
}

#if defined(_WIN32)
ETH_VST3_EXPORT bool InitDll() { return true; }
ETH_VST3_EXPORT bool ExitDll() { return true; }
#else
ETH_VST3_EXPORT bool ModuleEntry(void*) { return true; }
ETH_VST3_EXPORT bool ModuleExit() { return true; }
#endif
