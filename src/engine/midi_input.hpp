#pragma once

#include "core/midi_types.hpp"
#include "core/types.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ethdaw {

struct MidiInputPortInfo {
    std::string id;      // Platform identifier (e.g., "alsa:hw:1,0", "dev:/dev/snd/midiC1D0", "winmm:0")
    std::string name;    // Human-readable port name
    std::string backend; // "ALSA RawMIDI", "DevMIDI", "WinMM", "PipeFD"
};

// Stateful byte-stream MIDI 1.0 parser supporting Running Status, SysEx, and interleaved System Realtime.
class MidiStreamParser {
public:
    using EventCallback = std::function<void(const MidiEvent&)>;

    void reset();
    void feed(const uint8_t* data, size_t len, const EventCallback& cb);
    void feedByte(uint8_t b, const EventCallback& cb);

private:
    uint8_t running_status_ = 0;
    uint8_t msg_bytes_[3]{};
    int expected_data_ = 0;
    int received_data_ = 0;
    bool in_sysex_ = false;
    std::vector<uint8_t> sysex_buf_;

    static int expectedDataBytes(uint8_t status);
    void emitChannelMessage(uint8_t status, uint8_t d1, uint8_t d2, const EventCallback& cb);
};

// Cross-platform real-time MIDI input manager (Linux ALSA RawMIDI via dlopen / /dev/snd/midi*, Windows WinMM).
class MidiInputManager {
public:
    using MidiCallback = std::function<void(const MidiEvent&)>;

    MidiInputManager();
    ~MidiInputManager();

    MidiInputManager(const MidiInputManager&) = delete;
    MidiInputManager& operator=(const MidiInputManager&) = delete;

    static std::vector<MidiInputPortInfo> listPorts();

    void setCallback(MidiCallback cb);

    Result openPort(const std::string& port_id);
    // Open an existing POSIX file descriptor (e.g., pipe read end) for deterministic testing or custom streams.
    Result openRawFd(int fd, const std::string& label = "RawFD", bool take_ownership = false);
    void close();

    bool isOpen() const { return running_.load(std::memory_order_acquire); }
    std::string activePortName() const;

    // Directly inject raw MIDI bytes through the parser (thread-safe, useful for virtual/loopback input)
    void injectRawBytes(const uint8_t* data, size_t len);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;

    mutable std::mutex cb_mutex_;
    MidiCallback callback_;
    MidiStreamParser inject_parser_;

    std::atomic<bool> running_{false};
    std::string active_port_name_;

    void dispatchEvent(const MidiEvent& ev);
};

} // namespace ethdaw
