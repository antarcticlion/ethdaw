#include "engine/midi_input.hpp"
#include "core/utf8_path.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
    #include <mmsystem.h>
#else
    #include <dlfcn.h>
    #include <errno.h>
    #include <fcntl.h>
    #include <poll.h>
    #include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace ethdaw {

// ======================== MidiStreamParser ========================

void MidiStreamParser::reset() {
    running_status_ = 0;
    expected_data_ = 0;
    received_data_ = 0;
    in_sysex_ = false;
    sysex_buf_.clear();
}

int MidiStreamParser::expectedDataBytes(uint8_t status) {
    uint8_t hi = status & 0xF0u;
    if (hi == 0xC0u || hi == 0xD0u) return 1;
    if (hi >= 0x80u && hi <= 0xE0u) return 2;
    if (status == 0xF1u || status == 0xF3u) return 1;
    if (status == 0xF2u) return 2;
    return 0;
}

void MidiStreamParser::emitChannelMessage(uint8_t status, uint8_t d1, uint8_t d2, const EventCallback& cb) {
    if (!cb) return;
    MidiEvent ev;
    ev.tick = 0;
    ev.channel = status & 0x0Fu;
    ev.data1 = d1 & 0x7Fu;
    ev.data2 = d2 & 0x7Fu;

    switch (status & 0xF0u) {
        case 0x80u: ev.kind = MidiEventKind::NoteOff; break;
        case 0x90u:
            ev.kind = (ev.data2 == 0) ? MidiEventKind::NoteOff : MidiEventKind::NoteOn;
            break;
        case 0xA0u: ev.kind = MidiEventKind::PolyPressure; break;
        case 0xB0u: ev.kind = MidiEventKind::ControlChange; break;
        case 0xC0u: ev.kind = MidiEventKind::ProgramChange; ev.data2 = 0; break;
        case 0xD0u: ev.kind = MidiEventKind::ChannelPressure; ev.data2 = 0; break;
        case 0xE0u: ev.kind = MidiEventKind::PitchBend; break;
        default: return;
    }
    cb(ev);
}

void MidiStreamParser::feed(const uint8_t* data, size_t len, const EventCallback& cb) {
    if (!data) return;
    for (size_t i = 0; i < len; ++i) {
        feedByte(data[i], cb);
    }
}

void MidiStreamParser::feedByte(uint8_t b, const EventCallback& cb) {
    // System Real-Time messages (0xF8..0xFF) can be interleaved anywhere without disturbing Running Status or SysEx
    if (b >= 0xF8u) {
        return;
    }

    if (b == 0xF0u) {
        in_sysex_ = true;
        running_status_ = 0;
        expected_data_ = 0;
        received_data_ = 0;
        sysex_buf_.clear();
        sysex_buf_.push_back(0xF0u);
        return;
    }

    if (b == 0xF7u) {
        if (in_sysex_) {
            sysex_buf_.push_back(0xF7u);
            if (cb) {
                MidiEvent ev;
                ev.kind = MidiEventKind::SysEx;
                ev.bytes = sysex_buf_;
                cb(ev);
            }
            sysex_buf_.clear();
            in_sysex_ = false;
        }
        return;
    }

    if (b & 0x80u) {
        // Any other status byte terminates an unterminated SysEx
        in_sysex_ = false;
        sysex_buf_.clear();

        if (b < 0xF0u) {
            running_status_ = b;
            expected_data_ = expectedDataBytes(b);
            received_data_ = 0;
        } else {
            // System Common cancels Running Status
            running_status_ = 0;
            expected_data_ = expectedDataBytes(b);
            received_data_ = 0;
        }
        return;
    }

    // Data byte (0x00..0x7F)
    if (in_sysex_) {
        if (sysex_buf_.size() < 65536) {
            sysex_buf_.push_back(b);
        }
        return;
    }

    if (running_status_ == 0 || expected_data_ <= 0) {
        return;
    }

    msg_bytes_[received_data_++] = b;
    if (received_data_ >= expected_data_) {
        uint8_t d1 = msg_bytes_[0];
        uint8_t d2 = (expected_data_ >= 2) ? msg_bytes_[1] : 0;
        received_data_ = 0; // Keep running_status_ active for subsequent messages
        emitChannelMessage(running_status_, d1, d2, cb);
    }
}

// ======================== MidiInputManager ========================

#if !defined(_WIN32)
namespace {

// Minimal dlopen ABI for ALSA RawMIDI (libasound.so.2) — zero compile-time header dependency
struct AlsaRawMidiApi {
    void* handle = nullptr;
    int (*rawmidi_open)(void** inputp, void** outputp, const char* name, int mode) = nullptr;
    int (*rawmidi_close)(void* rmidi) = nullptr;
    ssize_t (*rawmidi_read)(void* rmidi, void* buffer, size_t size) = nullptr;
    int (*card_next)(int* card) = nullptr;

    bool load() {
        if (handle) return true;
        handle = dlopen("libasound.so.2", RTLD_LAZY | RTLD_LOCAL);
        if (!handle) handle = dlopen("libasound.so", RTLD_LAZY | RTLD_LOCAL);
        if (!handle) return false;
        rawmidi_open  = reinterpret_cast<decltype(rawmidi_open)>(dlsym(handle, "snd_rawmidi_open"));
        rawmidi_close = reinterpret_cast<decltype(rawmidi_close)>(dlsym(handle, "snd_rawmidi_close"));
        rawmidi_read  = reinterpret_cast<decltype(rawmidi_read)>(dlsym(handle, "snd_rawmidi_read"));
        card_next     = reinterpret_cast<decltype(card_next)>(dlsym(handle, "snd_card_next"));
        if (!rawmidi_open || !rawmidi_close || !rawmidi_read) {
            dlclose(handle);
            handle = nullptr;
            return false;
        }
        return true;
    }

    ~AlsaRawMidiApi() {
        if (handle) dlclose(handle);
    }
};

} // namespace
#endif

struct MidiInputManager::Impl {
    std::thread reader_thread;
    MidiStreamParser parser;

#if defined(_WIN32)
    HMIDIIN h_midi_in = nullptr;
    MidiInputManager* owner = nullptr;

    static void CALLBACK winmmProc(HMIDIIN, UINT wMsg, DWORD_PTR dwInstance, DWORD_PTR dwParam1, DWORD_PTR) {
        auto* self = reinterpret_cast<Impl*>(dwInstance);
        if (!self || !self->owner) return;
        if (wMsg == MIM_DATA) {
            uint8_t bytes[3] = {
                static_cast<uint8_t>(dwParam1 & 0xFFu),
                static_cast<uint8_t>((dwParam1 >> 8) & 0xFFu),
                static_cast<uint8_t>((dwParam1 >> 16) & 0xFFu)
            };
            int len = 1;
            uint8_t hi = bytes[0] & 0xF0u;
            if (hi == 0xC0u || hi == 0xD0u) len = 2;
            else if (hi >= 0x80u && hi <= 0xE0u) len = 3;
            self->parser.feed(bytes, static_cast<size_t>(len), [self](const MidiEvent& ev) {
                self->owner->dispatchEvent(ev);
            });
        }
    }
#else
    AlsaRawMidiApi alsa;
    void* alsa_handle = nullptr;
    int raw_fd = -1;
    bool owns_fd = false;
#endif
};

MidiInputManager::MidiInputManager() : impl_(std::make_unique<Impl>()) {}

MidiInputManager::~MidiInputManager() {
    close();
}

std::vector<MidiInputPortInfo> MidiInputManager::listPorts() {
    std::vector<MidiInputPortInfo> ports;
#if defined(_WIN32)
    UINT n = midiInGetNumDevs();
    for (UINT i = 0; i < n; ++i) {
        MIDIINCAPSW caps{};
        if (midiInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
            ports.push_back({"winmm:" + std::to_string(i), utf8FromWide(caps.szPname), "WinMM"});
        }
    }
#else
    // 1. Enumerate kernel RawMIDI device nodes (/dev/snd/midiC*D*, /dev/midi*)
    std::error_code ec;
    if (fs::exists("/dev/snd", ec)) {
        for (const auto& entry : fs::directory_iterator("/dev/snd", ec)) {
            std::string fn = entry.path().filename().string();
            if (fn.rfind("midiC", 0) == 0) {
                std::string full = entry.path().string();
                ports.push_back({"dev:" + full, "ALSA RawMIDI (" + fn + ")", "DevMIDI"});
            }
        }
    }
    for (int i = 0; i < 8; ++i) {
        std::string dev = (i == 0) ? "/dev/midi" : ("/dev/midi" + std::to_string(i));
        if (fs::exists(dev, ec)) {
            ports.push_back({"dev:" + dev, "MIDI Device (" + dev + ")", "DevMIDI"});
        }
    }

    // 2. Also advertise ALSA virtual rawmidi device if libasound.so.2 is available
    AlsaRawMidiApi alsa;
    if (alsa.load() && alsa.card_next) {
        int card = -1;
        while (alsa.card_next(&card) == 0 && card >= 0) {
            std::string hw = "hw:" + std::to_string(card) + ",0";
            void* test_in = nullptr;
            // Non-blocking probe (SND_RAWMIDI_NONBLOCK = 2)
            if (alsa.rawmidi_open(&test_in, nullptr, hw.c_str(), 2) == 0 && test_in) {
                alsa.rawmidi_close(test_in);
                ports.push_back({"alsa:" + hw, "ALSA RawMIDI (" + hw + ")", "ALSA RawMIDI"});
            }
        }
    }
#endif
    return ports;
}

void MidiInputManager::setCallback(MidiCallback cb) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    callback_ = std::move(cb);
}

void MidiInputManager::dispatchEvent(const MidiEvent& ev) {
    MidiCallback cb;
    {
        std::lock_guard<std::mutex> lock(cb_mutex_);
        cb = callback_;
    }
    if (cb) cb(ev);
}

void MidiInputManager::injectRawBytes(const uint8_t* data, size_t len) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    MidiCallback cb = callback_;
    inject_parser_.feed(data, len, cb);
}

Result MidiInputManager::openPort(const std::string& port_id) {
    close();
    if (port_id.empty()) return Result::fail("Empty MIDI port_id");

#if defined(_WIN32)
    UINT dev_id = 0;
    if (port_id.rfind("winmm:", 0) == 0) {
        dev_id = static_cast<UINT>(std::stoul(port_id.substr(6)));
    }
    impl_->owner = this;
    impl_->parser.reset();
    MMRESULT mr = midiInOpen(&impl_->h_midi_in, dev_id,
                             reinterpret_cast<DWORD_PTR>(&Impl::winmmProc),
                             reinterpret_cast<DWORD_PTR>(impl_.get()),
                             CALLBACK_FUNCTION);
    if (mr != MMSYSERR_NOERROR) {
        impl_->h_midi_in = nullptr;
        return Result::fail("WinMM midiInOpen failed for " + port_id);
    }
    midiInStart(impl_->h_midi_in);
    active_port_name_ = port_id;
    running_.store(true, std::memory_order_release);
    return Result::success();
#else
    if (port_id.rfind("alsa:", 0) == 0) {
        std::string alsa_name = port_id.substr(5);
        if (!impl_->alsa.load()) {
            return Result::fail("libasound.so.2 not available for ALSA RawMIDI");
        }
        // Open with SND_RAWMIDI_NONBLOCK (2) so reader loop can exit promptly on close()
        if (impl_->alsa.rawmidi_open(&impl_->alsa_handle, nullptr, alsa_name.c_str(), 2) != 0 || !impl_->alsa_handle) {
            return Result::fail("snd_rawmidi_open failed for " + alsa_name);
        }
        impl_->parser.reset();
        active_port_name_ = port_id;
        running_.store(true, std::memory_order_release);
        impl_->reader_thread = std::thread([this]() {
            uint8_t buf[256];
            while (running_.load(std::memory_order_acquire)) {
                ssize_t n = impl_->alsa.rawmidi_read(impl_->alsa_handle, buf, sizeof(buf));
                if (n > 0) {
                    impl_->parser.feed(buf, static_cast<size_t>(n), [this](const MidiEvent& ev) {
                        dispatchEvent(ev);
                    });
                } else {
                    std::this_thread::sleep_for(std::chrono::milliseconds(4));
                }
            }
        });
        return Result::success();
    }

    std::string dev_path = (port_id.rfind("dev:", 0) == 0) ? port_id.substr(4) : port_id;
    int fd = ::open(dev_path.c_str(), O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        return Result::fail("Cannot open MIDI device " + dev_path + ": " + std::strerror(errno));
    }
    return openRawFd(fd, dev_path, /*take_ownership=*/true);
#endif
}

Result MidiInputManager::openRawFd(int fd, const std::string& label, bool take_ownership) {
    close();
#if defined(_WIN32)
    (void)fd; (void)label; (void)take_ownership;
    return Result::fail("openRawFd is POSIX-only");
#else
    if (fd < 0) return Result::fail("Invalid MIDI file descriptor");
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    impl_->raw_fd = fd;
    impl_->owns_fd = take_ownership;
    impl_->parser.reset();
    active_port_name_ = label;
    running_.store(true, std::memory_order_release);

    impl_->reader_thread = std::thread([this]() {
        uint8_t buf[256];
        while (running_.load(std::memory_order_acquire)) {
            struct pollfd pfd{};
            pfd.fd = impl_->raw_fd;
            pfd.events = POLLIN;
            int pr = ::poll(&pfd, 1, 20);
            if (pr > 0 && (pfd.revents & POLLIN)) {
                ssize_t n = ::read(impl_->raw_fd, buf, sizeof(buf));
                if (n > 0) {
                    impl_->parser.feed(buf, static_cast<size_t>(n), [this](const MidiEvent& ev) {
                        dispatchEvent(ev);
                    });
                } else if (n == 0) {
                    break; // EOF on pipe
                }
            }
        }
    });
    return Result::success();
#endif
}

void MidiInputManager::close() {
    running_.store(false, std::memory_order_release);
#if defined(_WIN32)
    if (impl_ && impl_->h_midi_in) {
        midiInStop(impl_->h_midi_in);
        midiInClose(impl_->h_midi_in);
        impl_->h_midi_in = nullptr;
    }
#else
    if (impl_) {
        if (impl_->reader_thread.joinable()) {
            impl_->reader_thread.join();
        }
        if (impl_->alsa_handle) {
            impl_->alsa.rawmidi_close(impl_->alsa_handle);
            impl_->alsa_handle = nullptr;
        }
        if (impl_->raw_fd >= 0) {
            if (impl_->owns_fd) ::close(impl_->raw_fd);
            impl_->raw_fd = -1;
            impl_->owns_fd = false;
        }
    }
#endif
    active_port_name_.clear();
}

std::string MidiInputManager::activePortName() const {
    return active_port_name_;
}

} // namespace ethdaw
