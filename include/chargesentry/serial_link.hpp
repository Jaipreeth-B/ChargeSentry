// serial_link.hpp - byte link from the isolator to the Arduino Uno.
//
// Link specs:
//   /dev/serusb1        real USB-CDC serial (QNX devc-serusb), 115200 8N1 raw,
//                       NO software flow control (QNX SDP 8.0 known issues
//                       2967436 / 2968229) and no hardware flow control
//   fifo:/tmp/cs_uno    two named pipes (<path>.cmd, <path>.ack) talking to
//                       cs_uno_sim - for VirtualBox / dev hosts without a Uno
//   none                discard commands (pure logic runs)
#pragma once

#include <cstddef>
#include <string>

namespace cs {

class SerialLink {
public:
    enum class Mode { None = 0, Device = 1, Fifo = 2 };

    SerialLink() = default;
    ~SerialLink();
    SerialLink(const SerialLink&) = delete;
    SerialLink& operator=(const SerialLink&) = delete;

    // role_is_controller: true for the isolator, false for the Uno simulator
    // (which uses the FIFO pair the other way round).
    bool open(const std::string& spec, int baud, bool role_is_controller, std::string& err);
    void close();

    // Non-blocking write of a whole line. Returns false if it could not be
    // written completely right now (the caller simply sends a newer frame
    // on the next heartbeat instead of queuing stale ones).
    bool write(const char* data, std::size_t len);

    // Waits up to timeout_ms for input. Returns bytes read, 0 on timeout,
    // -1 on error.
    long read(char* buf, std::size_t cap, int timeout_ms);

    Mode mode() const { return mode_; }
    bool isOpen() const { return mode_ == Mode::None || (rfd_ >= 0 && wfd_ >= 0); }

private:
    Mode mode_ = Mode::None;
    int rfd_ = -1;
    int wfd_ = -1;
};

}  // namespace cs
