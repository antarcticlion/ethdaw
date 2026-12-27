#pragma once

#include <cstdint>
#include <cstring>
#include <string>

#if defined(_WIN32)
    #define ETH_VST3_API __stdcall
    #define ETH_VST3_COM_COMPATIBLE 1
#else
    #define ETH_VST3_API
    #define ETH_VST3_COM_COMPATIBLE 0
#endif

namespace ethdaw {
namespace vst3 {

// Basic VST3 scalar types
using int8    = std::int8_t;
using uint8   = std::uint8_t;
using int16   = std::int16_t;
using uint16  = std::uint16_t;
using int32   = std::int32_t;
using uint32  = std::uint32_t;
using int64   = std::int64_t;
using uint64  = std::uint64_t;
using TBool   = uint8;
using char8   = char;
using char16  = char16_t;
using TChar   = char16;
using CStringA = const char8*;
using FIDString = const char8*;
using TUID    = char8[16];
using tresult = int32;

using ParamID    = uint32;
using ParamValue = double;
using Sample32   = float;
using Sample64   = double;
using SampleRate = double;
using SpeakerArrangement = uint64;
using TSamples   = int64;
using TQuarterNotes = double;
using UnitID     = int32;
using ProgramListID = int32;
using CtrlNumber = int16;
using String128  = TChar[128];

// Standard VST3 result codes (COM-compatible on Windows, linear on POSIX)
#if ETH_VST3_COM_COMPATIBLE
inline constexpr tresult kNoInterface     = static_cast<tresult>(0x80004002L);
inline constexpr tresult kResultOk        = static_cast<tresult>(0x00000000L);
inline constexpr tresult kResultTrue      = kResultOk;
inline constexpr tresult kResultFalse     = static_cast<tresult>(0x00000001L);
inline constexpr tresult kInvalidArgument = static_cast<tresult>(0x80070057L);
inline constexpr tresult kNotImplemented  = static_cast<tresult>(0x80004001L);
inline constexpr tresult kInternalError   = static_cast<tresult>(0x80004005L);
inline constexpr tresult kNotInitialized  = static_cast<tresult>(0x8000FFFFL);
inline constexpr tresult kOutOfMemory     = static_cast<tresult>(0x8007000EL);
#else
inline constexpr tresult kNoInterface     = -1;
inline constexpr tresult kResultOk        = 0;
inline constexpr tresult kResultTrue      = 0;
inline constexpr tresult kResultFalse     = 1;
inline constexpr tresult kInvalidArgument = 2;
inline constexpr tresult kNotImplemented  = 3;
inline constexpr tresult kInternalError   = 4;
inline constexpr tresult kNotInitialized  = 5;
inline constexpr tresult kOutOfMemory     = 6;
#endif

// Platform-accurate 16-byte TUID builder matching Steinberg INLINE_UID
struct FUID {
    TUID data{};

    constexpr FUID() = default;
    constexpr FUID(uint32 l1, uint32 l2, uint32 l3, uint32 l4) : data{
#if ETH_VST3_COM_COMPATIBLE
        static_cast<char8>((l1 & 0x000000FFu)      ), static_cast<char8>((l1 & 0x0000FF00u) >>  8),
        static_cast<char8>((l1 & 0x00FF0000u) >> 16), static_cast<char8>((l1 & 0xFF000000u) >> 24),
        static_cast<char8>((l2 & 0x00FF0000u) >> 16), static_cast<char8>((l2 & 0xFF000000u) >> 24),
        static_cast<char8>((l2 & 0x000000FFu)      ), static_cast<char8>((l2 & 0x0000FF00u) >>  8),
        static_cast<char8>((l3 & 0xFF000000u) >> 24), static_cast<char8>((l3 & 0x00FF0000u) >> 16),
        static_cast<char8>((l3 & 0x0000FF00u) >>  8), static_cast<char8>((l3 & 0x000000FFu)      ),
        static_cast<char8>((l4 & 0xFF000000u) >> 24), static_cast<char8>((l4 & 0x00FF0000u) >> 16),
        static_cast<char8>((l4 & 0x0000FF00u) >>  8), static_cast<char8>((l4 & 0x000000FFu)      )
#else
        static_cast<char8>((l1 & 0xFF000000u) >> 24), static_cast<char8>((l1 & 0x00FF0000u) >> 16),
        static_cast<char8>((l1 & 0x0000FF00u) >>  8), static_cast<char8>((l1 & 0x000000FFu)      ),
        static_cast<char8>((l2 & 0xFF000000u) >> 24), static_cast<char8>((l2 & 0x00FF0000u) >> 16),
        static_cast<char8>((l2 & 0x0000FF00u) >>  8), static_cast<char8>((l2 & 0x000000FFu)      ),
        static_cast<char8>((l3 & 0xFF000000u) >> 24), static_cast<char8>((l3 & 0x00FF0000u) >> 16),
        static_cast<char8>((l3 & 0x0000FF00u) >>  8), static_cast<char8>((l3 & 0x000000FFu)      ),
        static_cast<char8>((l4 & 0xFF000000u) >> 24), static_cast<char8>((l4 & 0x00FF0000u) >> 16),
        static_cast<char8>((l4 & 0x0000FF00u) >>  8), static_cast<char8>((l4 & 0x000000FFu)      )
#endif
    } {}
};

inline bool uidEqual(const TUID a, const TUID b) {
    return std::memcmp(a, b, 16) == 0;
}

inline std::string uidToHex(const TUID uid) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out(32, '0');
    for (int i = 0; i < 16; ++i) {
        uint8 b = static_cast<uint8>(uid[i]);
        out[i * 2 + 0] = kHex[(b >> 4) & 0x0Fu];
        out[i * 2 + 1] = kHex[b & 0x0Fu];
    }
    return out;
}

inline bool hexToUid(const std::string& hex, TUID out) {
    if (hex.size() != 32) return false;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (int i = 0; i < 16; ++i) {
        int hi = nibble(hex[i * 2 + 0]);
        int lo = nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<char8>((hi << 4) | lo);
    }
    return true;
}

inline std::string utf16ToUtf8(const char16* s, size_t max_len = 128) {
    std::string out;
    if (!s) return out;
    for (size_t i = 0; i < max_len && s[i] != 0; ++i) {
        uint32 cp = static_cast<uint16>(s[i]);
        if (cp < 0x80u) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }
    return out;
}

inline void utf8ToUtf16(const std::string& in, char16* out, size_t out_cap) {
    if (!out || out_cap == 0) return;
    size_t j = 0;
    for (size_t i = 0; i < in.size() && j + 1 < out_cap; ++i) {
        unsigned char c = static_cast<unsigned char>(in[i]);
        if (c < 0x80u) {
            out[j++] = static_cast<char16>(c);
        } else if ((c & 0xE0u) == 0xC0u && i + 1 < in.size()) {
            uint16 cp = static_cast<uint16>(((c & 0x1Fu) << 6) | (static_cast<unsigned char>(in[i + 1]) & 0x3Fu));
            out[j++] = static_cast<char16>(cp);
            ++i;
        } else if ((c & 0xF0u) == 0xE0u && i + 2 < in.size()) {
            uint16 cp = static_cast<uint16>(((c & 0x0Fu) << 12) |
                                            ((static_cast<unsigned char>(in[i + 1]) & 0x3Fu) << 6) |
                                            (static_cast<unsigned char>(in[i + 2]) & 0x3Fu));
            out[j++] = static_cast<char16>(cp);
            i += 2;
        } else {
            out[j++] = static_cast<char16>('?');
        }
    }
    out[j] = 0;
}

// ---- Verified Steinberg VST3 Interface IIDs ----
inline constexpr FUID kFUnknownIID          {0x00000000u, 0x00000000u, 0xC0000000u, 0x00000046u};
inline constexpr FUID kIPluginBaseIID       {0x22888DDBu, 0x156E45AEu, 0x8358B348u, 0x08190625u};
inline constexpr FUID kIPluginFactoryIID    {0x7A4D811Cu, 0x52114A1Fu, 0xAED9D2EEu, 0x0B43BF9Fu};
inline constexpr FUID kIPluginFactory2IID   {0x0007B650u, 0xF24B4C0Bu, 0xA464EDB9u, 0xF00B2ABBu};
inline constexpr FUID kIPluginFactory3IID   {0x4555A2ABu, 0xC1234E57u, 0x9B122910u, 0x36878931u};
inline constexpr FUID kIBStreamIID          {0xC3BF6EA2u, 0x30994752u, 0x9B6BF990u, 0x1EE33E9Bu};
inline constexpr FUID kIHostApplicationIID  {0x58E595CCu, 0xDB2D4969u, 0x8B6AAF8Cu, 0x36A664E5u};
inline constexpr FUID kIConnectionPointIID  {0x70A4156Fu, 0x6E6E4026u, 0x989148BFu, 0xAA60D8D1u};
inline constexpr FUID kIComponentIID        {0xE831FF31u, 0xF2D54301u, 0x928EBBEEu, 0x25697802u};
inline constexpr FUID kIAudioProcessorIID   {0x42043F99u, 0xB7DA453Cu, 0xA569E79Du, 0x9AAEC33Du};
inline constexpr FUID kIEditControllerIID   {0xDCD7BBE3u, 0x7742448Du, 0xA874AACC,  0x979C759Eu};
inline constexpr FUID kIComponentHandlerIID {0x93A0BEA3u, 0x0BD045DBu, 0x8E890B0Cu, 0xC1E46AC6u};
inline constexpr FUID kIMidiMappingIID      {0xDF0FF9F7u, 0x49B74669u, 0xB63AB732u, 0x7ADBF5E5u};
inline constexpr FUID kIEventListIID        {0x3A2C4214u, 0x346349FEu, 0xB2C4F397u, 0xB9695A44u};
inline constexpr FUID kIParamValueQueueIID  {0x01263A18u, 0xED074F6Fu, 0x98C9D356u, 0x4686F9BAu};
inline constexpr FUID kIParameterChangesIID {0xA4779663u, 0x0BB64A56u, 0xB44384A8u, 0x466FEB9Du};
inline constexpr FUID kIPlugViewIID         {0x5BC32507u, 0xD06049EAu, 0xA6151B52u, 0x2B755B29u};
inline constexpr FUID kIPlugFrameIID        {0x367FAF01u, 0xAFA94693u, 0x8D4DA2A0u, 0xED0882A3u};
inline constexpr FUID kIEventHandlerIID     {0x561E65C9u, 0x13A0496Fu, 0x813A2C35u, 0x654D7983u};
inline constexpr FUID kITimerHandlerIID     {0x10BDD94Fu, 0x41424774u, 0x821FAD8Fu, 0xECA72CA9u};
inline constexpr FUID kIRunLoopIID          {0x18C35366u, 0x97764F1Au, 0x9C5B8385u, 0x7A871389u};

// ---- Base COM-like Interfaces ----
class FUnknown {
public:
    virtual tresult ETH_VST3_API queryInterface(const TUID _iid, void** obj) = 0;
    virtual uint32  ETH_VST3_API addRef() = 0;
    virtual uint32  ETH_VST3_API release() = 0;
};

class IPluginBase : public FUnknown {
public:
    virtual tresult ETH_VST3_API initialize(FUnknown* context) = 0;
    virtual tresult ETH_VST3_API terminate() = 0;
};

enum SeekMode : int32 {
    kIBSeekSet = 0,
    kIBSeekCur = 1,
    kIBSeekEnd = 2
};

class IBStream : public FUnknown {
public:
    virtual tresult ETH_VST3_API read(void* buffer, int32 numBytes, int32* numBytesRead = nullptr) = 0;
    virtual tresult ETH_VST3_API write(void* buffer, int32 numBytes, int32* numBytesWritten = nullptr) = 0;
    virtual tresult ETH_VST3_API seek(int64 pos, int32 mode, int64* result = nullptr) = 0;
    virtual tresult ETH_VST3_API tell(int64* pos) = 0;
};

// ---- Factory Structs & Interfaces (8-byte packed per Steinberg falignpush.h) ----
#pragma pack(push, 8)

struct PFactoryInfo {
    enum { kURLSize = 256, kEmailSize = 128, kNameSize = 64 };
    char8 vendor[kNameSize]{};
    char8 url[kURLSize]{};
    char8 email[kEmailSize]{};
    int32 flags = 0;
};

struct PClassInfo {
    enum { kCategorySize = 32, kNameSize = 64 };
    TUID cid{};
    int32 cardinality = 0;
    char8 category[kCategorySize]{};
    char8 name[kNameSize]{};
};

struct PClassInfo2 {
    enum {
        kCategorySize = 32,
        kNameSize = 64,
        kVendorSize = 64,
        kVersionSize = 64,
        kSubCategoriesSize = 128
    };
    TUID cid{};
    int32 cardinality = 0;
    char8 category[kCategorySize]{};
    char8 name[kNameSize]{};
    uint32 classFlags = 0;
    char8 subCategories[kSubCategoriesSize]{};
    char8 vendor[kVendorSize]{};
    char8 version[kVersionSize]{};
    char8 sdkVersion[kVersionSize]{};
};

struct PClassInfoW {
    TUID cid{};
    int32 cardinality = 0;
    char8 category[32]{};
    char16 name[64]{};
    uint32 classFlags = 0;
    char8 subCategories[128]{};
    char16 vendor[64]{};
    char16 version[64]{};
    char16 sdkVersion[64]{};
};

class IPluginFactory : public FUnknown {
public:
    virtual tresult ETH_VST3_API getFactoryInfo(PFactoryInfo* info) = 0;
    virtual int32   ETH_VST3_API countClasses() = 0;
    virtual tresult ETH_VST3_API getClassInfo(int32 index, PClassInfo* info) = 0;
    virtual tresult ETH_VST3_API createInstance(FIDString cid, FIDString _iid, void** obj) = 0;
};

class IPluginFactory2 : public IPluginFactory {
public:
    virtual tresult ETH_VST3_API getClassInfo2(int32 index, PClassInfo2* info) = 0;
};

class IPluginFactory3 : public IPluginFactory2 {
public:
    virtual tresult ETH_VST3_API getClassInfoUnicode(int32 index, PClassInfoW* info) = 0;
    virtual tresult ETH_VST3_API setHostContext(FUnknown* context) = 0;
};

class IHostApplication : public FUnknown {
public:
    virtual tresult ETH_VST3_API getName(String128 name) = 0;
    virtual tresult ETH_VST3_API createInstance(TUID cid, TUID _iid, void** obj) = 0;
};

class IMessage;
class IConnectionPoint : public FUnknown {
public:
    virtual tresult ETH_VST3_API connect(IConnectionPoint* other) = 0;
    virtual tresult ETH_VST3_API disconnect(IConnectionPoint* other) = 0;
    virtual tresult ETH_VST3_API notify(IMessage* message) = 0;
};

// ---- VST3 Audio / Component / Processor / Controller ----
enum MediaTypes : int32 {
    kAudio = 0,
    kEvent = 1,
    kNumMediaTypes = 2
};

enum BusDirections : int32 {
    kInput = 0,
    kOutput = 1
};

enum BusTypes : int32 {
    kMain = 0,
    kAux = 1
};

struct BusInfo {
    int32 mediaType = 0;
    int32 direction = 0;
    int32 channelCount = 0;
    String128 name{};
    int32 busType = 0;
    uint32 flags = 0;
};

struct RoutingInfo {
    int32 mediaType = 0;
    int32 busIndex = 0;
    int32 channel = 0;
};

class IComponent : public IPluginBase {
public:
    virtual tresult ETH_VST3_API getControllerClassId(TUID classId) = 0;
    virtual tresult ETH_VST3_API setIoMode(int32 mode) = 0;
    virtual int32   ETH_VST3_API getBusCount(int32 type, int32 dir) = 0;
    virtual tresult ETH_VST3_API getBusInfo(int32 type, int32 dir, int32 index, BusInfo& bus) = 0;
    virtual tresult ETH_VST3_API getRoutingInfo(RoutingInfo& inInfo, RoutingInfo& outInfo) = 0;
    virtual tresult ETH_VST3_API activateBus(int32 type, int32 dir, int32 index, TBool state) = 0;
    virtual tresult ETH_VST3_API setActive(TBool state) = 0;
    virtual tresult ETH_VST3_API setState(IBStream* state) = 0;
    virtual tresult ETH_VST3_API getState(IBStream* state) = 0;
};

enum ProcessModes : int32 {
    kRealtime = 0,
    kPrefetch = 1,
    kOffline  = 2
};

enum SymbolicSampleSizes : int32 {
    kSample32 = 0,
    kSample64 = 1
};

struct ProcessSetup {
    int32 processMode = kRealtime;
    int32 symbolicSampleSize = kSample32;
    int32 maxSamplesPerBlock = 512;
    SampleRate sampleRate = 48000.0;
};

struct AudioBusBuffers {
    int32 numChannels = 0;
    uint64 silenceFlags = 0;
    union {
        Sample32** channelBuffers32;
        Sample64** channelBuffers64;
    };
};

struct FrameRate {
    uint32 framesPerSecond = 30;
    uint32 flags = 0;
};

struct Chord {
    uint8 keyNote = 0;
    uint8 rootNote = 0;
    int16 chordMask = 0;
};

struct ProcessContext {
    enum StatesAndFlags : uint32 {
        kPlaying          = 1u << 1,
        kCycleActive      = 1u << 2,
        kRecording        = 1u << 3,
        kSystemTimeValid  = 1u << 8,
        kContTimeValid    = 1u << 17,
        kProjectTimeMusicValid = 1u << 9,
        kBarPositionValid = 1u << 11,
        kCycleValid       = 1u << 12,
        kTempoValid       = 1u << 10,
        kTimeSigValid     = 1u << 13,
        kChordValid       = 1u << 18,
        kSmpteValid       = 1u << 14,
        kClockValid       = 1u << 15
    };
    uint32 state = 0;
    double sampleRate = 48000.0;
    TSamples projectTimeSamples = 0;
    int64 systemTime = 0;
    TSamples continousTimeSamples = 0;
    TQuarterNotes projectTimeMusic = 0.0;
    TQuarterNotes barPositionMusic = 0.0;
    TQuarterNotes cycleStartMusic = 0.0;
    TQuarterNotes cycleEndMusic = 0.0;
    double tempo = 120.0;
    int32 timeSigNumerator = 4;
    int32 timeSigDenominator = 4;
    Chord chord{};
    int32 smpteOffsetSubframes = 0;
    FrameRate frameRate{};
    int32 samplesToNextClock = 0;
};

// ---- Parameter Changes ----
class IParamValueQueue : public FUnknown {
public:
    virtual ParamID ETH_VST3_API getParameterId() = 0;
    virtual int32   ETH_VST3_API getPointCount() = 0;
    virtual tresult ETH_VST3_API getPoint(int32 index, int32& sampleOffset, ParamValue& value) = 0;
    virtual tresult ETH_VST3_API addPoint(int32 sampleOffset, ParamValue value, int32& index) = 0;
};

class IParameterChanges : public FUnknown {
public:
    virtual int32             ETH_VST3_API getParameterCount() = 0;
    virtual IParamValueQueue* ETH_VST3_API getParameterData(int32 index) = 0;
    virtual IParamValueQueue* ETH_VST3_API addParameterData(const ParamID& id, int32& index) = 0;
};

// ---- MIDI / Note Events ----
struct NoteOnEvent {
    int16 channel = 0;
    int16 pitch = 0;
    float tuning = 0.0f;
    float velocity = 0.0f;
    int32 length = 0;
    int32 noteId = -1;
};

struct NoteOffEvent {
    int16 channel = 0;
    int16 pitch = 0;
    float velocity = 0.0f;
    int32 noteId = -1;
    float tuning = 0.0f;
};

struct DataEvent {
    uint32 size = 0;
    uint32 type = 0; // 0 = kMidiSysEx
    const uint8* bytes = nullptr;
};

struct PolyPressureEvent {
    int16 channel = 0;
    int16 pitch = 0;
    float pressure = 0.0f;
    int32 noteId = -1;
};

struct NoteExpressionValueEvent {
    uint32 typeId = 0;
    int32 noteId = -1;
    double value = 0.0;
};

struct Event {
    enum EventTypes : uint16 {
        kNoteOnEvent              = 0,
        kNoteOffEvent             = 1,
        kDataEvent                = 2,
        kPolyPressureEvent        = 3,
        kNoteExpressionValueEvent = 4
    };
    int32 busIndex = 0;
    int32 sampleOffset = 0;
    TQuarterNotes ppqPosition = 0.0;
    uint16 flags = 0;
    uint16 type = 0;
    union {
        NoteOnEvent noteOn;
        NoteOffEvent noteOff;
        DataEvent data;
        PolyPressureEvent polyPressure;
        NoteExpressionValueEvent noteExpressionValue;
    };
};

class IEventList : public FUnknown {
public:
    virtual int32   ETH_VST3_API getEventCount() = 0;
    virtual tresult ETH_VST3_API getEvent(int32 index, Event& e) = 0;
    virtual tresult ETH_VST3_API addEvent(Event& e) = 0;
};

struct ProcessData {
    int32 processMode = kRealtime;
    int32 symbolicSampleSize = kSample32;
    int32 numSamples = 0;
    int32 numInputs = 0;
    int32 numOutputs = 0;
    AudioBusBuffers* inputs = nullptr;
    AudioBusBuffers* outputs = nullptr;
    IParameterChanges* inputParameterChanges = nullptr;
    IParameterChanges* outputParameterChanges = nullptr;
    IEventList* inputEvents = nullptr;
    IEventList* outputEvents = nullptr;
    ProcessContext* processContext = nullptr;
};

class IAudioProcessor : public FUnknown {
public:
    virtual tresult ETH_VST3_API setBusArrangements(SpeakerArrangement* inputs, int32 numIns,
                                                    SpeakerArrangement* outputs, int32 numOuts) = 0;
    virtual tresult ETH_VST3_API getBusArrangement(int32 dir, int32 index, SpeakerArrangement& arr) = 0;
    virtual tresult ETH_VST3_API canProcessSampleSize(int32 symbolicSampleSize) = 0;
    virtual uint32  ETH_VST3_API getLatencySamples() = 0;
    virtual tresult ETH_VST3_API setupProcessing(ProcessSetup& setup) = 0;
    virtual tresult ETH_VST3_API setProcessing(TBool state) = 0;
    virtual tresult ETH_VST3_API process(ProcessData& data) = 0;
    virtual uint32  ETH_VST3_API getTailSamples() = 0;
};

// ---- Edit Controller, Parameters & MIDI CC Mapping ----
struct ParameterInfo {
    enum ParameterFlags : int32 {
        kNoFlags         = 0,
        kCanAutomate     = 1 << 0,
        kIsReadOnly      = 1 << 1,
        kIsWrapAround    = 1 << 2,
        kIsList          = 1 << 3,
        kIsHidden        = 1 << 4,
        kIsProgramChange = 1 << 15,
        kIsBypass        = 1 << 16
    };
    ParamID id = 0;
    String128 title{};
    String128 shortTitle{};
    String128 units{};
    int32 stepCount = 0;
    ParamValue defaultNormalizedValue = 0.0;
    UnitID unitId = 0;
    int32 flags = 0;
};

class IComponentHandler : public FUnknown {
public:
    virtual tresult ETH_VST3_API beginEdit(ParamID id) = 0;
    virtual tresult ETH_VST3_API performEdit(ParamID id, ParamValue valueNormalized) = 0;
    virtual tresult ETH_VST3_API endEdit(ParamID id) = 0;
    virtual tresult ETH_VST3_API restartComponent(int32 flags) = 0;
};

struct ViewRect {
    int32 left = 0;
    int32 top = 0;
    int32 right = 0;
    int32 bottom = 0;
};

// Platform native view type identifiers (Steinberg pluginterfaces/gui/iplugview.h)
inline constexpr FIDString kPlatformTypeHWND             = "HWND";
inline constexpr FIDString kPlatformTypeX11EmbedWindowID = "X11EmbedWindowID";

// Linux VST3 RunLoop interfaces (Steinberg::Linux::IEventHandler, ITimerHandler, IRunLoop)
using FileDescriptor = int;
using TimerInterval  = uint64;

class IEventHandler : public FUnknown {
public:
    virtual void ETH_VST3_API onFDIsSet(FileDescriptor fd) = 0;
};

class ITimerHandler : public FUnknown {
public:
    virtual void ETH_VST3_API onTimer() = 0;
};

class IRunLoop : public FUnknown {
public:
    virtual tresult ETH_VST3_API registerEventHandler(IEventHandler* handler, FileDescriptor fd) = 0;
    virtual tresult ETH_VST3_API unregisterEventHandler(IEventHandler* handler) = 0;
    virtual tresult ETH_VST3_API registerTimer(ITimerHandler* handler, TimerInterval milliseconds) = 0;
    virtual tresult ETH_VST3_API unregisterTimer(ITimerHandler* handler) = 0;
};

class IPlugView;
class IPlugFrame : public FUnknown {
public:
    virtual tresult ETH_VST3_API resizeView(IPlugView* view, ViewRect* newSize) = 0;
};

class IPlugView : public FUnknown {
public:
    virtual tresult ETH_VST3_API isPlatformTypeSupported(FIDString type) = 0;
    virtual tresult ETH_VST3_API attached(void* parent, FIDString type) = 0;
    virtual tresult ETH_VST3_API removed() = 0;
    virtual tresult ETH_VST3_API onWheel(float distance) = 0;
    virtual tresult ETH_VST3_API onKeyDown(char16 key, int16 keyCode, int16 modifiers) = 0;
    virtual tresult ETH_VST3_API onKeyUp(char16 key, int16 keyCode, int16 modifiers) = 0;
    virtual tresult ETH_VST3_API getSize(ViewRect* size) = 0;
    virtual tresult ETH_VST3_API onSize(ViewRect* newSize) = 0;
    virtual tresult ETH_VST3_API onFocus(TBool state) = 0;
    virtual tresult ETH_VST3_API setFrame(IPlugFrame* frame) = 0;
    virtual tresult ETH_VST3_API canResize() = 0;
    virtual tresult ETH_VST3_API checkSizeConstraint(ViewRect* rect) = 0;
};

class IEditController : public IPluginBase {
public:
    virtual tresult    ETH_VST3_API setComponentState(IBStream* state) = 0;
    virtual tresult    ETH_VST3_API setState(IBStream* state) = 0;
    virtual tresult    ETH_VST3_API getState(IBStream* state) = 0;
    virtual int32      ETH_VST3_API getParameterCount() = 0;
    virtual tresult    ETH_VST3_API getParameterInfo(int32 paramIndex, ParameterInfo& info) = 0;
    virtual tresult    ETH_VST3_API getParamStringByValue(ParamID id, ParamValue valueNormalized, String128 string) = 0;
    virtual tresult    ETH_VST3_API getParamValueByString(ParamID id, TChar* string, ParamValue& valueNormalized) = 0;
    virtual ParamValue ETH_VST3_API normalizedParamToPlain(ParamID id, ParamValue valueNormalized) = 0;
    virtual ParamValue ETH_VST3_API plainParamToNormalized(ParamID id, ParamValue plainValue) = 0;
    virtual ParamValue ETH_VST3_API getParamNormalized(ParamID id) = 0;
    virtual tresult    ETH_VST3_API setParamNormalized(ParamID id, ParamValue value) = 0;
    virtual tresult    ETH_VST3_API setComponentHandler(IComponentHandler* handler) = 0;
    virtual IPlugView* ETH_VST3_API createView(FIDString name) = 0;
};

// Standard VST3 ControllerNumbers for IMidiMapping (0..127 = MIDI CC, 128 = AfterTouch, 129 = PitchBend)
inline constexpr CtrlNumber kCtrlAfterTouch = 128;
inline constexpr CtrlNumber kCtrlPitchBend  = 129;

class IMidiMapping : public FUnknown {
public:
    virtual tresult ETH_VST3_API getMidiControllerAssignment(int32 busIndex, int16 channel,
                                                             CtrlNumber midiControllerNumber,
                                                             ParamID& id) = 0;
};

// Speaker Arrangements (Steinberg Vst::SpeakerArr)
inline constexpr SpeakerArrangement kArrMono   = 1ull << 2; // kSpeakerM / C
inline constexpr SpeakerArrangement kArrStereo = (1ull << 0) | (1ull << 1); // L | R
inline constexpr SpeakerArrangement kArr50     = (1ull << 0) | (1ull << 1) | (1ull << 2) | (1ull << 4) | (1ull << 5);
inline constexpr SpeakerArrangement kArr51     = kArr50 | (1ull << 3);
inline constexpr SpeakerArrangement kArr70     = kArr50 | (1ull << 9) | (1ull << 10);
inline constexpr SpeakerArrangement kArr71     = kArr51 | (1ull << 9) | (1ull << 10);

#pragma pack(pop)

// Module entry point signatures
using FnGetPluginFactory = IPluginFactory* (ETH_VST3_API *)();
using FnModuleEntry      = bool (*)(void*);
using FnModuleExit       = bool (*)();
using FnInitDll          = bool (*)();
using FnExitDll          = bool (*)();

} // namespace vst3
} // namespace ethdaw
