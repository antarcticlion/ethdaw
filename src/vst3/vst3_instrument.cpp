#include "vst3/vst3_instrument.hpp"
#include "core/app_info.hpp"
#include "core/utf8_path.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#else
    #include <dlfcn.h>
#endif

namespace fs = std::filesystem;

namespace ethdaw {
namespace {

using namespace vst3;

// ---- Host IBStream Implementation (in-memory read/write) ----
class MemoryBStream final : public IBStream {
public:
    explicit MemoryBStream(std::vector<uint8_t> initial = {})
        : data_(std::move(initial)), pos_(0) {}

    tresult ETH_VST3_API queryInterface(const TUID _iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (uidEqual(_iid, kFUnknownIID.data) || uidEqual(_iid, kIBStreamIID.data)) {
            addRef();
            *obj = static_cast<IBStream*>(this);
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

    tresult ETH_VST3_API read(void* buffer, int32 numBytes, int32* numBytesRead) override {
        if (!buffer || numBytes < 0) return kInvalidArgument;
        int64 avail = static_cast<int64>(data_.size()) - pos_;
        int32 to_read = (avail > 0) ? static_cast<int32>(std::min<int64>(avail, numBytes)) : 0;
        if (to_read > 0) {
            std::memcpy(buffer, data_.data() + pos_, static_cast<size_t>(to_read));
            pos_ += to_read;
        }
        if (numBytesRead) *numBytesRead = to_read;
        return kResultOk;
    }

    tresult ETH_VST3_API write(void* buffer, int32 numBytes, int32* numBytesWritten) override {
        if (!buffer || numBytes < 0) return kInvalidArgument;
        if (numBytes > 0) {
            size_t end_pos = static_cast<size_t>(pos_) + static_cast<size_t>(numBytes);
            if (end_pos > data_.size()) data_.resize(end_pos, 0);
            std::memcpy(data_.data() + pos_, buffer, static_cast<size_t>(numBytes));
            pos_ += numBytes;
        }
        if (numBytesWritten) *numBytesWritten = numBytes;
        return kResultOk;
    }

    tresult ETH_VST3_API seek(int64 pos, int32 mode, int64* result) override {
        int64 next = pos_;
        if (mode == kIBSeekSet) next = pos;
        else if (mode == kIBSeekCur) next = pos_ + pos;
        else if (mode == kIBSeekEnd) next = static_cast<int64>(data_.size()) + pos;
        else return kInvalidArgument;
        if (next < 0) next = 0;
        pos_ = next;
        if (result) *result = pos_;
        return kResultOk;
    }

    tresult ETH_VST3_API tell(int64* pos) override {
        if (!pos) return kInvalidArgument;
        *pos = pos_;
        return kResultOk;
    }

    const std::vector<uint8_t>& bytes() const { return data_; }
    void rewind() { pos_ = 0; }

private:
    std::atomic<uint32> ref_count_{1};
    std::vector<uint8_t> data_;
    int64 pos_ = 0;
};

// ---- Host IHostApplication Implementation ----
class HostApplication final : public IHostApplication {
public:
    tresult ETH_VST3_API queryInterface(const TUID _iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (uidEqual(_iid, kFUnknownIID.data) || uidEqual(_iid, kIHostApplicationIID.data)) {
            addRef();
            *obj = static_cast<IHostApplication*>(this);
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

    tresult ETH_VST3_API getName(String128 name) override {
        utf8ToUtf16(kAudioClient, name, 128);
        return kResultOk;
    }

    tresult ETH_VST3_API createInstance(TUID, TUID, void** obj) override {
        if (obj) *obj = nullptr;
        return kNotImplemented;
    }

private:
    std::atomic<uint32> ref_count_{1};
};

// ---- Host IEventList Implementation ----
class HostEventList final : public IEventList {
public:
    tresult ETH_VST3_API queryInterface(const TUID _iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (uidEqual(_iid, kFUnknownIID.data) || uidEqual(_iid, kIEventListIID.data)) {
            addRef();
            *obj = static_cast<IEventList*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }

    uint32 ETH_VST3_API addRef() override { return ++ref_count_; }
    uint32 ETH_VST3_API release() override { return --ref_count_; } // owned by stack/Impl

    int32 ETH_VST3_API getEventCount() override {
        return static_cast<int32>(events_.size());
    }

    tresult ETH_VST3_API getEvent(int32 index, Event& e) override {
        if (index < 0 || static_cast<size_t>(index) >= events_.size()) return kInvalidArgument;
        e = events_[static_cast<size_t>(index)];
        return kResultOk;
    }

    tresult ETH_VST3_API addEvent(Event& e) override {
        events_.push_back(e);
        return kResultOk;
    }

    void clear() { events_.clear(); }

private:
    std::atomic<uint32> ref_count_{1};
    std::vector<Event> events_;
};

// ---- Host IParamValueQueue & IParameterChanges Implementation ----
class HostParamValueQueue final : public IParamValueQueue {
public:
    explicit HostParamValueQueue(ParamID pid = 0) : param_id_(pid) {}

    tresult ETH_VST3_API queryInterface(const TUID _iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (uidEqual(_iid, kFUnknownIID.data) || uidEqual(_iid, kIParamValueQueueIID.data)) {
            addRef();
            *obj = static_cast<IParamValueQueue*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }

    uint32 ETH_VST3_API addRef() override { return ++ref_count_; }
    uint32 ETH_VST3_API release() override { return --ref_count_; }

    ParamID ETH_VST3_API getParameterId() override { return param_id_; }
    int32 ETH_VST3_API getPointCount() override { return static_cast<int32>(points_.size()); }

    tresult ETH_VST3_API getPoint(int32 index, int32& sampleOffset, ParamValue& value) override {
        if (index < 0 || static_cast<size_t>(index) >= points_.size()) return kInvalidArgument;
        sampleOffset = points_[static_cast<size_t>(index)].offset;
        value = points_[static_cast<size_t>(index)].value;
        return kResultOk;
    }

    tresult ETH_VST3_API addPoint(int32 sampleOffset, ParamValue value, int32& index) override {
        // Keep sorted by sampleOffset (update if exact same offset exists)
        for (size_t i = 0; i < points_.size(); ++i) {
            if (points_[i].offset == sampleOffset) {
                points_[i].value = value;
                index = static_cast<int32>(i);
                return kResultOk;
            }
            if (points_[i].offset > sampleOffset) {
                points_.insert(points_.begin() + static_cast<ptrdiff_t>(i), {sampleOffset, value});
                index = static_cast<int32>(i);
                return kResultOk;
            }
        }
        index = static_cast<int32>(points_.size());
        points_.push_back({sampleOffset, value});
        return kResultOk;
    }

    void reset(ParamID pid) {
        param_id_ = pid;
        points_.clear();
    }

private:
    struct Point { int32 offset; ParamValue value; };
    std::atomic<uint32> ref_count_{1};
    ParamID param_id_ = 0;
    std::vector<Point> points_;
};

class HostParameterChanges final : public IParameterChanges {
public:
    tresult ETH_VST3_API queryInterface(const TUID _iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (uidEqual(_iid, kFUnknownIID.data) || uidEqual(_iid, kIParameterChangesIID.data)) {
            addRef();
            *obj = static_cast<IParameterChanges*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }

    uint32 ETH_VST3_API addRef() override { return ++ref_count_; }
    uint32 ETH_VST3_API release() override { return --ref_count_; }

    int32 ETH_VST3_API getParameterCount() override {
        return static_cast<int32>(active_count_);
    }

    IParamValueQueue* ETH_VST3_API getParameterData(int32 index) override {
        if (index < 0 || static_cast<size_t>(index) >= active_count_) return nullptr;
        return queues_[static_cast<size_t>(index)].get();
    }

    IParamValueQueue* ETH_VST3_API addParameterData(const ParamID& id, int32& index) override {
        for (size_t i = 0; i < active_count_; ++i) {
            if (queues_[i]->getParameterId() == id) {
                index = static_cast<int32>(i);
                return queues_[i].get();
            }
        }
        if (active_count_ == queues_.size()) {
            queues_.push_back(std::make_unique<HostParamValueQueue>(id));
        } else {
            queues_[active_count_]->reset(id);
        }
        index = static_cast<int32>(active_count_);
        return queues_[active_count_++].get();
    }

    void addChange(ParamID id, int32 sample_offset, ParamValue val) {
        int32 qidx = 0;
        IParamValueQueue* q = addParameterData(id, qidx);
        if (q) {
            int32 pidx = 0;
            q->addPoint(sample_offset, val, pidx);
        }
    }

    void clear() { active_count_ = 0; }

private:
    std::atomic<uint32> ref_count_{1};
    std::vector<std::unique_ptr<HostParamValueQueue>> queues_;
    size_t active_count_ = 0;
};

// ---- Host IComponentHandler Implementation ----
class HostComponentHandler final : public IComponentHandler {
public:
    tresult ETH_VST3_API queryInterface(const TUID _iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (uidEqual(_iid, kFUnknownIID.data) || uidEqual(_iid, kIComponentHandlerIID.data)) {
            addRef();
            *obj = static_cast<IComponentHandler*>(this);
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

    tresult ETH_VST3_API beginEdit(ParamID) override { return kResultOk; }

    tresult ETH_VST3_API performEdit(ParamID id, ParamValue valueNormalized) override {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        pending_edits_[id] = valueNormalized;
        return kResultOk;
    }

    tresult ETH_VST3_API endEdit(ParamID) override { return kResultOk; }
    tresult ETH_VST3_API restartComponent(int32) override { return kResultOk; }

    void drainPending(HostParameterChanges& out) {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        for (const auto& kv : pending_edits_) {
            out.addChange(kv.first, 0, kv.second);
        }
        pending_edits_.clear();
    }

private:
    std::atomic<uint32> ref_count_{1};
    std::mutex pending_mutex_;
    std::unordered_map<ParamID, ParamValue> pending_edits_;
};

// State binary envelope: "ETHV3ST\0" + uint32 comp_len + comp_bytes + uint32 ctrl_len + ctrl_bytes
void appendLE32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

uint32_t readLE32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

SpeakerArrangement speakerArrangementForChannels(uint32_t ch) {
    switch (ch) {
        case 1: return kArrMono;
        case 2: return kArrStereo;
        case 5: return kArr50;
        case 6: return kArr51;
        case 7: return kArr70;
        case 8: return kArr71;
        default: return kArrStereo;
    }
}

} // namespace

struct Vst3Instrument::Impl {
#if defined(_WIN32)
    HMODULE lib_handle = nullptr;
    FnExitDll fn_exit_dll = nullptr;
#else
    void* lib_handle = nullptr;
    FnModuleExit fn_module_exit = nullptr;
#endif
    HostApplication* host_app = nullptr;
    HostComponentHandler* handler = nullptr;

    IPluginFactory* factory = nullptr;
    IComponent* component = nullptr;
    IAudioProcessor* processor = nullptr;
    IEditController* controller = nullptr;
    bool separate_controller = false;
    IConnectionPoint* comp_cp = nullptr;
    IConnectionPoint* ctrl_cp = nullptr;
    IMidiMapping* midi_mapping = nullptr;

    bool active = false;
    bool processing = false;
    int32 num_audio_in_buses = 0;
    int32 num_audio_out_buses = 0;
    int32 num_event_in_buses = 0;

    HostEventList in_events;
    HostEventList out_events;
    // F0-framed SysEx payloads for the block currently being translated
    // (inner buffers stay valid while the outer vector reallocates)
    std::vector<std::vector<uint8_t>> sysex_buffers;
    HostParameterChanges in_params;
    HostParameterChanges out_params;

    // Pending host-set parameter changes queued for next processBlock
    std::mutex param_mutex;
    std::unordered_map<ParamID, ParamValue> host_param_queue;

    // Scratch zero input bus buffers (for plugins with sidechain/aux audio inputs)
    std::vector<float> dummy_in_buf;
    std::vector<float*> dummy_in_ptrs;
    std::vector<AudioBusBuffers> in_bus_bufs;

    // Active notes tracking for clean allNotesOff()
    std::vector<std::pair<uint8_t, uint8_t>> active_notes; // (ch, pitch)
    bool pending_all_notes_off = false;
};

Vst3Instrument::Vst3Instrument() : impl_(std::make_unique<Impl>()) {}

Vst3Instrument::~Vst3Instrument() {
    unload();
}

Result Vst3Instrument::load(const std::string& bundle_or_binary_path, const std::string& class_id_hex) {
    unload();

    std::string bin = Vst3Scanner::resolveModuleBinary(bundle_or_binary_path);
    if (bin.empty()) {
        return Result::fail("Cannot locate VST3 binary in: " + bundle_or_binary_path);
    }

#if defined(_WIN32)
    std::wstring wbin = wideFromUtf8(bin);
    HMODULE mod = LoadLibraryExW(wbin.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!mod) mod = LoadLibraryW(wbin.c_str());
    if (!mod) return Result::fail("LoadLibraryW failed: " + bin);
    auto fn_init = reinterpret_cast<FnInitDll>(GetProcAddress(mod, "InitDll"));
    impl_->fn_exit_dll = reinterpret_cast<FnExitDll>(GetProcAddress(mod, "ExitDll"));
    auto fn_factory = reinterpret_cast<FnGetPluginFactory>(GetProcAddress(mod, "GetPluginFactory"));
    impl_->lib_handle = mod;
    if (fn_init) fn_init();
#else
    void* mod = dlopen(bin.c_str(), RTLD_LOCAL | RTLD_NOW);
    if (!mod) {
        const char* e = dlerror();
        return Result::fail("dlopen failed for " + bin + ": " + (e ? e : "unknown"));
    }
    auto fn_entry = reinterpret_cast<FnModuleEntry>(dlsym(mod, "ModuleEntry"));
    impl_->fn_module_exit = reinterpret_cast<FnModuleExit>(dlsym(mod, "ModuleExit"));
    auto fn_factory = reinterpret_cast<FnGetPluginFactory>(dlsym(mod, "GetPluginFactory"));
    impl_->lib_handle = mod;
    if (fn_entry && !fn_entry(mod)) {
        unload();
        return Result::fail("VST3 ModuleEntry failed: " + bin);
    }
#endif

    if (!fn_factory) {
        unload();
        return Result::fail("Missing GetPluginFactory symbol: " + bin);
    }

    impl_->factory = fn_factory();
    if (!impl_->factory) {
        unload();
        return Result::fail("GetPluginFactory returned null: " + bin);
    }

    // Locate target Audio Module Class
    TUID target_cid{};
    bool has_target_cid = (!class_id_hex.empty() && hexToUid(class_id_hex, target_cid));
    bool found_class = false;

    PFactoryInfo finfo{};
    impl_->factory->getFactoryInfo(&finfo);

    IPluginFactory2* factory2 = nullptr;
    impl_->factory->queryInterface(kIPluginFactory2IID.data, reinterpret_cast<void**>(&factory2));

    int32 nclasses = impl_->factory->countClasses();
    for (int32 i = 0; i < nclasses; ++i) {
        TUID cid{};
        std::string cat, cname, vendor = finfo.vendor, ver, sub;
        if (factory2) {
            PClassInfo2 ci2{};
            if (factory2->getClassInfo2(i, &ci2) == kResultOk) {
                std::memcpy(cid, ci2.cid, 16);
                cat = ci2.category;
                cname = ci2.name;
                if (ci2.vendor[0]) vendor = ci2.vendor;
                ver = ci2.version;
                sub = ci2.subCategories;
            }
        } else {
            PClassInfo ci{};
            if (impl_->factory->getClassInfo(i, &ci) == kResultOk) {
                std::memcpy(cid, ci.cid, 16);
                cat = ci.category;
                cname = ci.name;
            }
        }
        if (cat != "Audio Module Class") continue;
        if (has_target_cid && !uidEqual(cid, target_cid)) continue;

        std::memcpy(target_cid, cid, 16);
        info_.bundle_path = utf8FromFsPath(fsPathFromUtf8(bundle_or_binary_path).lexically_normal());
        info_.binary_path = bin;
        info_.class_id = uidToHex(cid);
        info_.name = cname;
        info_.vendor = vendor;
        info_.version = ver;
        info_.category = cat;
        info_.sub_categories = sub;
        info_.is_instrument = true;
        found_class = true;
        break;
    }
    if (factory2) factory2->release();

    if (!found_class) {
        unload();
        return Result::fail("No matching Audio Module Class found in VST3: " + bundle_or_binary_path);
    }

    // Create host application & component handler
    impl_->host_app = new HostApplication();
    impl_->handler = new HostComponentHandler();

    // Instantiate IComponent
    void* raw_comp = nullptr;
    tresult res = impl_->factory->createInstance(target_cid, kIComponentIID.data, &raw_comp);
    if (res != kResultOk || !raw_comp) {
        // Fallback: try FUnknown then queryInterface(IComponent)
        void* unk = nullptr;
        res = impl_->factory->createInstance(target_cid, kFUnknownIID.data, &unk);
        if (res == kResultOk && unk) {
            auto* f = static_cast<FUnknown*>(unk);
            f->queryInterface(kIComponentIID.data, &raw_comp);
            f->release();
        }
    }
    if (!raw_comp) {
        unload();
        return Result::fail("Failed to instantiate VST3 IComponent: " + info_.name);
    }
    impl_->component = static_cast<IComponent*>(raw_comp);

    if (impl_->component->initialize(impl_->host_app) != kResultOk) {
        unload();
        return Result::fail("VST3 IComponent::initialize failed: " + info_.name);
    }

    // Query IAudioProcessor
    void* raw_proc = nullptr;
    if (impl_->component->queryInterface(kIAudioProcessorIID.data, &raw_proc) != kResultOk || !raw_proc) {
        unload();
        return Result::fail("VST3 component does not implement IAudioProcessor: " + info_.name);
    }
    impl_->processor = static_cast<IAudioProcessor*>(raw_proc);

    // Obtain IEditController (single-component first, then separate controller class)
    void* raw_ctrl = nullptr;
    if (impl_->component->queryInterface(kIEditControllerIID.data, &raw_ctrl) == kResultOk && raw_ctrl) {
        impl_->controller = static_cast<IEditController*>(raw_ctrl);
        impl_->separate_controller = false;
    } else {
        TUID ctrl_cid{};
        if (impl_->component->getControllerClassId(ctrl_cid) == kResultOk) {
            if (impl_->factory->createInstance(ctrl_cid, kIEditControllerIID.data, &raw_ctrl) == kResultOk && raw_ctrl) {
                impl_->controller = static_cast<IEditController*>(raw_ctrl);
                impl_->separate_controller = true;
                if (impl_->controller->initialize(impl_->host_app) != kResultOk) {
                    impl_->controller->release();
                    impl_->controller = nullptr;
                    impl_->separate_controller = false;
                }
            }
        }
    }

    if (impl_->controller) {
        impl_->controller->setComponentHandler(impl_->handler);

        // Sync initial component state -> controller if separate
        if (impl_->separate_controller) {
            auto* ms = new MemoryBStream();
            if (impl_->component->getState(ms) == kResultOk) {
                ms->rewind();
                impl_->controller->setComponentState(ms);
            }
            ms->release();

            // Connect IConnectionPoint pair if both sides implement it
            void* c1 = nullptr;
            void* c2 = nullptr;
            if (impl_->component->queryInterface(kIConnectionPointIID.data, &c1) == kResultOk && c1 &&
                impl_->controller->queryInterface(kIConnectionPointIID.data, &c2) == kResultOk && c2) {
                impl_->comp_cp = static_cast<IConnectionPoint*>(c1);
                impl_->ctrl_cp = static_cast<IConnectionPoint*>(c2);
                impl_->comp_cp->connect(impl_->ctrl_cp);
                impl_->ctrl_cp->connect(impl_->comp_cp);
            } else {
                if (c1) static_cast<FUnknown*>(c1)->release();
                if (c2) static_cast<FUnknown*>(c2)->release();
            }
        }

        // Query IMidiMapping for MIDI CC / PitchBend -> ParamID routing
        void* raw_mm = nullptr;
        if (impl_->controller->queryInterface(kIMidiMappingIID.data, &raw_mm) == kResultOk && raw_mm) {
            impl_->midi_mapping = static_cast<IMidiMapping*>(raw_mm);
        }
    }

    // Inspect and activate Audio & Event buses
    impl_->num_audio_in_buses  = std::max<int32>(0, impl_->component->getBusCount(kAudio, kInput));
    impl_->num_audio_out_buses = std::max<int32>(0, impl_->component->getBusCount(kAudio, kOutput));
    impl_->num_event_in_buses  = std::max<int32>(0, impl_->component->getBusCount(kEvent, kInput));

    if (impl_->num_audio_out_buses == 0) {
        unload();
        return Result::fail("VST3 plugin has no audio output buses: " + info_.name);
    }

    BusInfo out_bus{};
    if (impl_->component->getBusInfo(kAudio, kOutput, 0, out_bus) == kResultOk &&
        out_bus.channelCount >= 1 && out_bus.channelCount <= 8) {
        output_channels_ = static_cast<uint32_t>(out_bus.channelCount);
    } else {
        output_channels_ = 2;
    }

    impl_->component->activateBus(kAudio, kOutput, 0, 1);
    for (int32 i = 0; i < impl_->num_event_in_buses; ++i) {
        impl_->component->activateBus(kEvent, kInput, i, 1);
    }
    for (int32 i = 0; i < impl_->num_audio_in_buses; ++i) {
        impl_->component->activateBus(kAudio, kInput, i, fx_mode_ && i == 0 ? 1 : 0);
    }

    SpeakerArrangement out_arr = speakerArrangementForChannels(output_channels_);
    fx_input_channels_ = 0;
    if (fx_mode_ && impl_->num_audio_in_buses > 0) {
        uint32_t in_avail = 0;
        BusInfo in_bus{};
        if (impl_->component->getBusInfo(kAudio, kInput, 0, in_bus) == kResultOk &&
            in_bus.channelCount >= 1 && in_bus.channelCount <= 8) {
            in_avail = static_cast<uint32_t>(in_bus.channelCount);
        }
        // Try requested input count first, then common fallbacks.
        std::vector<uint32_t> candidates;
        auto addCand = [&candidates, in_avail](uint32_t v) {
            if (v >= 1 && v <= 8 && v <= in_avail &&
                std::find(candidates.begin(), candidates.end(), v) == candidates.end()) {
                candidates.push_back(v);
            }
        };
        addCand(fx_requested_in_);
        addCand(2);
        addCand(in_avail);
        addCand(1);
        for (uint32_t c : candidates) {
            SpeakerArrangement in_arr = speakerArrangementForChannels(c);
            if (impl_->processor->setBusArrangements(&in_arr, 1, &out_arr, 1) == kResultOk) {
                fx_input_channels_ = c;
                break;
            }
        }
        if (fx_input_channels_ == 0) {
            // No input arrangement accepted: fall back to instrument-style
            // arrangement; processBlockFx will passthrough-copy.
            impl_->processor->setBusArrangements(nullptr, 0, &out_arr, 1);
        }
    } else {
        impl_->processor->setBusArrangements(nullptr, 0, &out_arr, 1);
    }

    loaded_ = true;
    prepare(sample_rate_, max_block_size_);
    return Result::success();
}

void Vst3Instrument::unload() {
    loaded_ = false;
    if (!impl_) return;

    if (impl_->processor && impl_->processing) {
        impl_->processor->setProcessing(0);
        impl_->processing = false;
    }
    if (impl_->component && impl_->active) {
        impl_->component->setActive(0);
        impl_->active = false;
    }
    if (impl_->comp_cp && impl_->ctrl_cp) {
        impl_->comp_cp->disconnect(impl_->ctrl_cp);
        impl_->ctrl_cp->disconnect(impl_->comp_cp);
    }
    if (impl_->comp_cp) { impl_->comp_cp->release(); impl_->comp_cp = nullptr; }
    if (impl_->ctrl_cp) { impl_->ctrl_cp->release(); impl_->ctrl_cp = nullptr; }
    if (impl_->midi_mapping) { impl_->midi_mapping->release(); impl_->midi_mapping = nullptr; }

    if (impl_->controller) {
        impl_->controller->setComponentHandler(nullptr);
        if (impl_->separate_controller) {
            impl_->controller->terminate();
        }
        impl_->controller->release();
        impl_->controller = nullptr;
        impl_->separate_controller = false;
    }
    if (impl_->processor) {
        impl_->processor->release();
        impl_->processor = nullptr;
    }
    if (impl_->component) {
        impl_->component->terminate();
        impl_->component->release();
        impl_->component = nullptr;
    }
    if (impl_->factory) {
        impl_->factory->release();
        impl_->factory = nullptr;
    }
    if (impl_->handler) { impl_->handler->release(); impl_->handler = nullptr; }
    if (impl_->host_app) { impl_->host_app->release(); impl_->host_app = nullptr; }

#if defined(_WIN32)
    if (impl_->lib_handle) {
        if (impl_->fn_exit_dll) impl_->fn_exit_dll();
        FreeLibrary(impl_->lib_handle);
        impl_->lib_handle = nullptr;
        impl_->fn_exit_dll = nullptr;
    }
#else
    if (impl_->lib_handle) {
        if (impl_->fn_module_exit) impl_->fn_module_exit();
        dlclose(impl_->lib_handle);
        impl_->lib_handle = nullptr;
        impl_->fn_module_exit = nullptr;
    }
#endif
    impl_->active_notes.clear();
}

void Vst3Instrument::reconfigureProcessing() {
    if (!loaded_ || !impl_->processor || !impl_->component) return;

    if (impl_->processing) {
        impl_->processor->setProcessing(0);
        impl_->processing = false;
    }
    if (impl_->active) {
        impl_->component->setActive(0);
        impl_->active = false;
    }

    ProcessSetup setup{};
    setup.processMode = offline_mode_ ? kOffline : kRealtime;
    setup.symbolicSampleSize = kSample32;
    setup.maxSamplesPerBlock = static_cast<int32>(max_block_size_);
    setup.sampleRate = static_cast<SampleRate>(sample_rate_);

    impl_->processor->setupProcessing(setup);
    impl_->component->setActive(1);
    impl_->active = true;
    impl_->processor->setProcessing(1);
    impl_->processing = true;

    impl_->dummy_in_buf.assign(max_block_size_, 0.0f);
    impl_->dummy_in_ptrs.assign(8, impl_->dummy_in_buf.data());
}

void Vst3Instrument::prepare(uint32_t sample_rate, uint32_t max_block_size) {
    sample_rate_ = (sample_rate > 0) ? sample_rate : 48000;
    max_block_size_ = std::max<uint32_t>(64, max_block_size);
    reconfigureProcessing();
}

void Vst3Instrument::setOfflineMode(bool offline) {
    if (offline_mode_ == offline) return;
    offline_mode_ = offline;
    reconfigureProcessing();
}

void Vst3Instrument::setTransportInfo(const ProcessTransportInfo& info) {
    transport_ = info;
}

void Vst3Instrument::reset() {
    impl_->active_notes.clear();
    impl_->pending_all_notes_off = false;
    if (loaded_) {
        reconfigureProcessing();
    }
}

void Vst3Instrument::allNotesOff() {
    impl_->pending_all_notes_off = true;
}

std::vector<InstrumentParamInfo> Vst3Instrument::getParameters() const {
    std::vector<InstrumentParamInfo> out;
    if (!loaded_ || !impl_->controller) return out;

    int32 count = impl_->controller->getParameterCount();
    out.reserve(static_cast<size_t>(std::max<int32>(0, count)));
    for (int32 i = 0; i < count; ++i) {
        ParameterInfo pi{};
        if (impl_->controller->getParameterInfo(i, pi) == kResultOk) {
            InstrumentParamInfo info;
            info.id = pi.id;
            info.title = utf16ToUtf8(pi.title, 128);
            info.short_title = utf16ToUtf8(pi.shortTitle, 128);
            info.units = utf16ToUtf8(pi.units, 128);
            info.step_count = pi.stepCount;
            info.default_normalized = pi.defaultNormalizedValue;
            info.current_normalized = impl_->controller->getParamNormalized(pi.id);
            info.can_automate = (pi.flags & ParameterInfo::kCanAutomate) != 0;
            info.read_only = (pi.flags & ParameterInfo::kIsReadOnly) != 0;
            info.is_hidden = (pi.flags & ParameterInfo::kIsHidden) != 0;
            out.push_back(std::move(info));
        }
    }
    return out;
}

double Vst3Instrument::getParameterNormalized(uint32_t param_id) const {
    if (!loaded_ || !impl_->controller) return 0.0;
    return impl_->controller->getParamNormalized(param_id);
}

bool Vst3Instrument::setParameterNormalized(uint32_t param_id, double value_0_to_1) {
    if (!loaded_) return false;
    double clamped = std::clamp(value_0_to_1, 0.0, 1.0);
    if (impl_->controller) {
        impl_->controller->setParamNormalized(param_id, clamped);
    }
    std::lock_guard<std::mutex> lock(impl_->param_mutex);
    impl_->host_param_queue[param_id] = clamped;
    return true;
}

std::string Vst3Instrument::formatParameterValue(uint32_t param_id, double value_0_to_1) const {
    if (loaded_ && impl_->controller) {
        String128 str{};
        if (impl_->controller->getParamStringByValue(param_id, std::clamp(value_0_to_1, 0.0, 1.0), str) == kResultOk) {
            std::string s = utf16ToUtf8(str, 128);
            if (!s.empty()) return s;
        }
    }
    return IInstrument::formatParameterValue(param_id, value_0_to_1);
}

Result Vst3Instrument::saveState(std::vector<uint8_t>& out_bytes) const {
    out_bytes.clear();
    if (!loaded_ || !impl_->component) return Result::fail("VST3 instrument is not loaded");

    auto* comp_stream = new MemoryBStream();
    impl_->component->getState(comp_stream);
    std::vector<uint8_t> comp_data = comp_stream->bytes();
    comp_stream->release();

    std::vector<uint8_t> ctrl_data;
    if (impl_->controller && impl_->separate_controller) {
        auto* ctrl_stream = new MemoryBStream();
        if (impl_->controller->getState(ctrl_stream) == kResultOk) {
            ctrl_data = ctrl_stream->bytes();
        }
        ctrl_stream->release();
    }

    // Envelope: "ETHV3ST\0" + comp_len + comp_data + ctrl_len + ctrl_data
    const char magic[8] = {'E', 'T', 'H', 'V', '3', 'S', 'T', '\0'};
    out_bytes.insert(out_bytes.end(), magic, magic + 8);
    appendLE32(out_bytes, static_cast<uint32_t>(comp_data.size()));
    out_bytes.insert(out_bytes.end(), comp_data.begin(), comp_data.end());
    appendLE32(out_bytes, static_cast<uint32_t>(ctrl_data.size()));
    out_bytes.insert(out_bytes.end(), ctrl_data.begin(), ctrl_data.end());
    return Result::success();
}

Result Vst3Instrument::loadState(const std::vector<uint8_t>& bytes) {
    if (!loaded_ || !impl_->component) return Result::fail("VST3 instrument is not loaded");
    if (bytes.empty()) return Result::success();

    std::vector<uint8_t> comp_data;
    std::vector<uint8_t> ctrl_data;

    if (bytes.size() >= 16 && std::memcmp(bytes.data(), "ETHV3ST\0", 8) == 0) {
        uint32_t clen = readLE32(bytes.data() + 8);
        if (12ull + clen + 4ull > bytes.size()) {
            return Result::fail("Corrupted ETHV3ST state envelope (component length out of bounds)");
        }
        comp_data.assign(bytes.begin() + 12, bytes.begin() + 12 + clen);
        uint32_t elen = readLE32(bytes.data() + 12 + clen);
        if (16ull + clen + elen > bytes.size()) {
            return Result::fail("Corrupted ETHV3ST state envelope (controller length out of bounds)");
        }
        ctrl_data.assign(bytes.begin() + 16 + clen, bytes.begin() + 16 + clen + elen);
    } else {
        // Accept raw component IBStream dumps too
        comp_data = bytes;
    }

    if (!comp_data.empty()) {
        auto* comp_stream = new MemoryBStream(comp_data);
        tresult r = impl_->component->setState(comp_stream);
        comp_stream->release();
        if (r != kResultOk && r != kNotImplemented) {
            return Result::fail("VST3 IComponent::setState failed");
        }
        if (impl_->controller) {
            auto* sync_stream = new MemoryBStream(comp_data);
            impl_->controller->setComponentState(sync_stream);
            sync_stream->release();
        }
    }

    if (!ctrl_data.empty() && impl_->controller && impl_->separate_controller) {
        auto* ctrl_stream = new MemoryBStream(ctrl_data);
        impl_->controller->setState(ctrl_stream);
        ctrl_stream->release();
    }

    return Result::success();
}

Result Vst3Instrument::saveStateToFile(const std::string& state_path) const {
    std::vector<uint8_t> bytes;
    Result r = saveState(bytes);
    if (!r) return r;

    fs::path p = fsPathFromUtf8(state_path);
    if (p.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
    }
    std::ofstream ofs = openOutputFileUtf8(state_path, std::ios::binary);
    if (!ofs) return Result::fail("Cannot write VST3 state file: " + state_path);
    ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!ofs) return Result::fail("Failed writing VST3 state file: " + state_path);
    return Result::success();
}

Result Vst3Instrument::loadStateFromFile(const std::string& state_path) {
    std::ifstream ifs = openInputFileUtf8(state_path, std::ios::binary);
    if (!ifs) return Result::fail("Cannot open VST3 state file: " + state_path);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    return loadState(bytes);
}

void Vst3Instrument::processBlockImpl(const std::vector<ScheduledMidiEvent>& events,
                                      AudioBuffer& out_buffer,
                                      uint32_t num_frames,
                                      const AudioBuffer* in_buffer) {
    if (out_buffer.numChannels() < output_channels_ || out_buffer.numFrames() < num_frames) {
        out_buffer.allocate(output_channels_, num_frames, sample_rate_,
                            inferChannelLayout(output_channels_), 0);
    }
    for (uint32_t c = 0; c < output_channels_; ++c) {
        std::fill(out_buffer.channels[c].begin(), out_buffer.channels[c].begin() + num_frames, 0.0f);
    }

    if (in_buffer && fx_input_channels_ == 0) {
        // FX mode but no input arrangement was negotiated: passthrough copy.
        uint32_t ch = std::min({static_cast<uint32_t>(in_buffer->numChannels()),
                                      static_cast<uint32_t>(out_buffer.numChannels()), 8u});
        uint32_t fr = std::min({num_frames,
                                      static_cast<uint32_t>(in_buffer->numFrames()),
                                      static_cast<uint32_t>(out_buffer.numFrames())});
        for (uint32_t c = 0; c < ch; ++c) {
            std::copy(in_buffer->channels[c].begin(),
                      in_buffer->channels[c].begin() + fr,
                      out_buffer.channels[c].begin());
        }
        for (uint32_t c = ch; c < out_buffer.numChannels() && c < 8; ++c) {
            std::fill(out_buffer.channels[c].begin(),
                      out_buffer.channels[c].begin() + std::min(num_frames, static_cast<uint32_t>(out_buffer.numFrames())), 0.0f);
        }
        return;
    }

    if (!loaded_ || !impl_->processor || num_frames == 0) return;

    if (num_frames > max_block_size_) {
        prepare(sample_rate_, num_frames);
    }

    impl_->in_events.clear();
    impl_->sysex_buffers.clear();
    impl_->out_events.clear();
    impl_->in_params.clear();
    impl_->out_params.clear();

    // 1. Drain controller GUI edits + host programmatic parameter changes
    if (impl_->handler) {
        impl_->handler->drainPending(impl_->in_params);
    }
    {
        std::lock_guard<std::mutex> lock(impl_->param_mutex);
        for (const auto& kv : impl_->host_param_queue) {
            impl_->in_params.addChange(kv.first, 0, kv.second);
        }
        impl_->host_param_queue.clear();
    }

    // 2. Pending All Notes Off
    if (impl_->pending_all_notes_off) {
        for (const auto& np : impl_->active_notes) {
            Event ve{};
            ve.busIndex = 0;
            ve.sampleOffset = 0;
            ve.type = Event::kNoteOffEvent;
            ve.noteOff.channel = np.first;
            ve.noteOff.pitch = np.second;
            ve.noteOff.velocity = 0.0f;
            ve.noteOff.noteId = -1;
            impl_->in_events.addEvent(ve);
        }
        impl_->active_notes.clear();
        impl_->pending_all_notes_off = false;
    }

    // 3. Translate ScheduledMidiEvent -> VST3 IEventList & IMidiMapping IParameterChanges
    for (const auto& se : events) {
        int32 offset = static_cast<int32>(std::min(se.sample_offset, num_frames - 1));
        const MidiEvent& m = se.event;
        uint8_t ch = m.channel & 0x0Fu;

        if (m.kind == MidiEventKind::NoteOn && m.data2 > 0) {
            Event ve{};
            ve.busIndex = 0;
            ve.sampleOffset = offset;
            ve.type = Event::kNoteOnEvent;
            ve.noteOn.channel = ch;
            ve.noteOn.pitch = m.data1 & 0x7Fu;
            ve.noteOn.tuning = 0.0f;
            ve.noteOn.velocity = static_cast<float>(m.data2 & 0x7Fu) / 127.0f;
            ve.noteOn.length = 0;
            ve.noteOn.noteId = -1;
            impl_->in_events.addEvent(ve);
            impl_->active_notes.push_back({ch, static_cast<uint8_t>(m.data1 & 0x7Fu)});
        } else if (m.kind == MidiEventKind::NoteOff ||
                   (m.kind == MidiEventKind::NoteOn && m.data2 == 0)) {
            uint8_t pitch = m.data1 & 0x7Fu;
            Event ve{};
            ve.busIndex = 0;
            ve.sampleOffset = offset;
            ve.type = Event::kNoteOffEvent;
            ve.noteOff.channel = ch;
            ve.noteOff.pitch = pitch;
            ve.noteOff.velocity = (m.kind == MidiEventKind::NoteOff)
                                      ? static_cast<float>(m.data2 & 0x7Fu) / 127.0f
                                      : 0.0f;
            ve.noteOff.noteId = -1;
            ve.noteOff.tuning = 0.0f;
            impl_->in_events.addEvent(ve);
            auto it = std::find(impl_->active_notes.begin(), impl_->active_notes.end(),
                                std::make_pair(ch, pitch));
            if (it != impl_->active_notes.end()) impl_->active_notes.erase(it);
        } else if (m.kind == MidiEventKind::PolyPressure) {
            Event ve{};
            ve.busIndex = 0;
            ve.sampleOffset = offset;
            ve.type = Event::kPolyPressureEvent;
            ve.polyPressure.channel = ch;
            ve.polyPressure.pitch = m.data1 & 0x7Fu;
            ve.polyPressure.pressure = static_cast<float>(m.data2 & 0x7Fu) / 127.0f;
            ve.polyPressure.noteId = -1;
            impl_->in_events.addEvent(ve);
        } else if (m.kind == MidiEventKind::SysEx && !m.bytes.empty()) {
            // Plugins expect F0...F7 framing; SMF payload lacks the F0 prefix.
            std::vector<uint8_t> framed;
            framed.reserve(m.bytes.size() + 1);
            framed.push_back(0xF0u);
            framed.insert(framed.end(), m.bytes.begin(), m.bytes.end());
            impl_->sysex_buffers.push_back(std::move(framed));
            Event ve{};
            ve.busIndex = 0;
            ve.sampleOffset = offset;
            ve.type = Event::kDataEvent;
            ve.data.size = static_cast<uint32>(impl_->sysex_buffers.back().size());
            ve.data.type = 0; // kMidiSysEx
            ve.data.bytes = impl_->sysex_buffers.back().data();
            impl_->in_events.addEvent(ve);
        } else if (impl_->midi_mapping) {
            ParamID pid = 0;
            if (m.kind == MidiEventKind::ControlChange) {
                if (impl_->midi_mapping->getMidiControllerAssignment(
                        0, ch, static_cast<CtrlNumber>(m.data1 & 0x7Fu), pid) == kResultOk) {
                    ParamValue norm = static_cast<double>(m.data2 & 0x7Fu) / 127.0;
                    impl_->in_params.addChange(pid, offset, norm);
                    if (impl_->controller) impl_->controller->setParamNormalized(pid, norm);
                }
            } else if (m.kind == MidiEventKind::PitchBend) {
                if (impl_->midi_mapping->getMidiControllerAssignment(0, ch, kCtrlPitchBend, pid) == kResultOk) {
                    ParamValue norm = static_cast<double>(m.pitchBendValue() + 8192) / 16383.0;
                    impl_->in_params.addChange(pid, offset, std::clamp(norm, 0.0, 1.0));
                    if (impl_->controller) impl_->controller->setParamNormalized(pid, std::clamp(norm, 0.0, 1.0));
                }
            } else if (m.kind == MidiEventKind::ChannelPressure) {
                if (impl_->midi_mapping->getMidiControllerAssignment(0, ch, kCtrlAfterTouch, pid) == kResultOk) {
                    ParamValue norm = static_cast<double>(m.data1 & 0x7Fu) / 127.0;
                    impl_->in_params.addChange(pid, offset, norm);
                    if (impl_->controller) impl_->controller->setParamNormalized(pid, norm);
                }
            } else if (m.kind == MidiEventKind::ProgramChange) {
                // Program changes reach IMidiMapping plugins as CtrlNumber 130
                // (Steinberg convention; surfgm maps it to a PC parameter).
                constexpr CtrlNumber kCtrlProgramChange = 130;
                if (impl_->midi_mapping->getMidiControllerAssignment(
                        0, ch, kCtrlProgramChange, pid) == kResultOk) {
                    ParamValue norm = static_cast<double>(m.data1 & 0x7Fu) / 127.0;
                    impl_->in_params.addChange(pid, offset, norm);
                    if (impl_->controller) impl_->controller->setParamNormalized(pid, norm);
                }
            }
        }
    }

    // 4. Prepare non-interleaved output pointers directly into AudioBuffer
    float* in_ptrs[8]{};
    AudioBusBuffers in_bus{};
    if (in_buffer) {
        for (uint32_t c = 0; c < fx_input_channels_ && c < 8; ++c) {
            in_ptrs[c] = (c < in_buffer->numChannels() && in_buffer->channels[c].data())
                             ? const_cast<float*>(in_buffer->channels[c].data())
                             : impl_->dummy_in_buf.data();
        }
        in_bus.numChannels = static_cast<int32>(fx_input_channels_);
        in_bus.silenceFlags = 0;
        in_bus.channelBuffers32 = in_ptrs;
    }
    float* out_ptrs[8]{};
    for (uint32_t c = 0; c < output_channels_ && c < 8; ++c) {
        out_ptrs[c] = out_buffer.channels[c].data();
    }

    AudioBusBuffers out_bus{};
    out_bus.numChannels = static_cast<int32>(output_channels_);
    out_bus.silenceFlags = 0;
    out_bus.channelBuffers32 = out_ptrs;

    ProcessContext pctx{};
    pctx.state = (transport_.playing ? ProcessContext::kPlaying : 0u) |
                 ProcessContext::kTempoValid |
                 ProcessContext::kTimeSigValid |
                 ProcessContext::kProjectTimeMusicValid;
    pctx.sampleRate = static_cast<double>(sample_rate_);
    pctx.projectTimeSamples = transport_.sample_pos;
    pctx.tempo = transport_.tempo_bpm > 0.0 ? transport_.tempo_bpm : 120.0;
    pctx.timeSigNumerator = transport_.time_sig_num > 0 ? transport_.time_sig_num : 4;
    pctx.timeSigDenominator = transport_.time_sig_den > 0 ? transport_.time_sig_den : 4;
    pctx.projectTimeMusic = (static_cast<double>(transport_.sample_pos) / pctx.sampleRate) * (pctx.tempo / 60.0);

    ProcessData pdata{};
    pdata.processMode = offline_mode_ ? kOffline : kRealtime;
    pdata.symbolicSampleSize = kSample32;
    pdata.numSamples = static_cast<int32>(num_frames);
    pdata.numInputs = in_buffer ? 1 : 0;
    pdata.numOutputs = 1;
    pdata.inputs = in_buffer ? &in_bus : nullptr;
    pdata.outputs = &out_bus;
    pdata.inputParameterChanges = &impl_->in_params;
    pdata.outputParameterChanges = &impl_->out_params;
    pdata.inputEvents = &impl_->in_events;
    pdata.outputEvents = &impl_->out_events;
    pdata.processContext = &pctx;

    impl_->processor->process(pdata);
}

void Vst3Instrument::processBlock(const std::vector<ScheduledMidiEvent>& events,
                                  AudioBuffer& out_buffer,
                                  uint32_t num_frames) {
    processBlockImpl(events, out_buffer, num_frames, nullptr);
}

void Vst3Instrument::processBlockFx(const std::vector<ScheduledMidiEvent>& events,
                                    AudioBuffer& in_buffer,
                                    AudioBuffer& out_buffer,
                                    uint32_t num_frames) {
    const uint32_t fr = std::min(num_frames, static_cast<uint32_t>(out_buffer.numFrames()));
    for (uint32_t c = output_channels_; c < out_buffer.numChannels() && c < 8; ++c) {
        std::fill(out_buffer.channels[c].begin(), out_buffer.channels[c].begin() + fr, 0.0f);
    }
    processBlockImpl(events, out_buffer, num_frames, &in_buffer);
}

namespace {

// Mirror of surfgm::vst3::ISurfBankPatchQuery (separate IID so older
// SurfGM builds fail QI cleanly instead of exposing a shorter vtable).
class ISurfBankPatchQueryMirror : public FUnknown {
public:
    virtual tresult ETH_VST3_API getChannelPresetName(uint8_t ch, char* outBuf, uint32_t cap) const noexcept = 0;
    virtual void ETH_VST3_API getChannelBankProgram(uint8_t ch, uint8_t* bankMsb, uint8_t* bankLsb, uint8_t* program) const noexcept = 0;
};

inline constexpr FUID kSurfBankPatchQueryIID{0x53555246u, 0x424E4B50u, 0x51A7C3D2u, 0x00000001u};

} // namespace

std::string Vst3Instrument::channelBankPatchLabel(int channel) const {
    if (!loaded_ || !impl_ || !impl_->component || channel < 1 || channel > 16) return "";
    void* obj = nullptr;
    if (impl_->component->queryInterface(kSurfBankPatchQueryIID.data, &obj) != kResultOk || !obj) return "";
    auto* insp = static_cast<ISurfBankPatchQueryMirror*>(obj);
    const uint8_t ch = static_cast<uint8_t>(channel - 1);
    char nameBuf[128]{};
    uint8_t msb = 0, lsb = 0, prog = 0;
    // Manual vtable dispatch (slots 3/4): a normal virtual call here was
    // devirtualized by GCC into a pure-virtual trap, since the mirror
    // interface has no concrete subclass in this translation unit.
    void** vt = *reinterpret_cast<void***>(insp);
    using PresetNameFn = tresult (*)(void*, uint8_t, char*, uint32_t);
    using BankProgramFn = void (*)(void*, uint8_t, uint8_t*, uint8_t*, uint8_t*);
    reinterpret_cast<PresetNameFn>(vt[3])(insp, ch, nameBuf, static_cast<uint32_t>(sizeof(nameBuf)));
    reinterpret_cast<BankProgramFn>(vt[4])(insp, ch, &msb, &lsb, &prog);
    insp->release();
    nameBuf[sizeof(nameBuf) - 1] = '\0';
    char buf[192];
    if (msb == 0 && lsb == 0) {
        std::snprintf(buf, sizeof(buf), "P%u: %s", static_cast<unsigned>(prog) + 1, nameBuf);
    } else {
        std::snprintf(buf, sizeof(buf), "B%u/%u P%u: %s",
                      static_cast<unsigned>(msb), static_cast<unsigned>(lsb),
                      static_cast<unsigned>(prog) + 1, nameBuf);
    }
    return buf;
}

vst3::IPlugView* Vst3Instrument::createPlugView() {
    if (!loaded_ || !impl_->controller) return nullptr;
    return impl_->controller->createView("editor");
}

vst3::IEditController* Vst3Instrument::editController() const {
    return (loaded_ && impl_) ? impl_->controller : nullptr;
}

} // namespace ethdaw
