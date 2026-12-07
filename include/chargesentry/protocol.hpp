// protocol.hpp - messages exchanged between ChargeSentry processes.
//
// On QNX these structs travel through native message passing
// (name_open / MsgSend / MsgReceive / MsgReply). On a Linux/macOS dev host
// the same bytes travel over a Unix datagram socket (see ipc.hpp).
//
// Every message starts with MsgHeader so the isolator can tell our messages
// from the QNX _IO_CONNECT message that name_open() sends: our types are
// outside the _IO_BASE.._IO_MAX range (0x100..0x1FF).
#pragma once

#include <cstddef>
#include <cstdint>

namespace cs::proto {

inline constexpr const char* kServiceName = "chargesentry";
inline constexpr int kNumBays = 2;

enum MsgType : uint16_t {
    kMsgSample = 0x4301,     // bay monitor -> isolator
    kMsgRearm = 0x4302,      // operator    -> isolator
    kMsgManualTrip = 0x4303, // operator    -> isolator
    kMsgStatus = 0x4304,     // operator    -> isolator
    kMsgMonitorHealth = 0x4305 // supervisor -> isolator
};

enum class Source : uint8_t { Unknown = 0, Physical = 1, Simulated = 2 };

inline const char* sourceName(Source s) {
    switch (s) {
        case Source::Physical: return "physical";
        case Source::Simulated: return "SIMULATED";
        default: return "unknown";
    }
}

struct MsgHeader {
    uint16_t type;
    uint16_t version;  // kVersion
};
inline constexpr uint16_t kVersion = 1;

struct SampleMsg {
    MsgHeader hdr;
    uint8_t bay;      // 1 or 2
    uint8_t source;   // Source
    uint8_t valid;    // 1 = sensor reported a good reading
    uint8_t reserved;
    uint32_t session; // changes when the producer restarts
    uint32_t seq;     // increments on every sample from that session
    int32_t temp_c_x10;
};

// kMsgRearm / kMsgManualTrip / kMsgMonitorHealth
struct BayCommandMsg {
    MsgHeader hdr;
    uint8_t bay;      // 1, 2, or 0 = all bays
    uint8_t arg;      // MonitorHealth: 1 = healthy, 0 = failed
    uint16_t reserved;
};

struct StatusRequestMsg {
    MsgHeader hdr;
};

// Generic reply. status == 0 means accepted.
struct Reply {
    int32_t status;
    char text[120];
};

struct BayStatus {
    uint8_t bay;
    uint8_t state;          // BayState
    uint8_t fault;          // Fault (last trip reason)
    uint8_t source;         // Source of last sample
    uint8_t has_sample;
    uint8_t monitor_failed;
    uint8_t output_on;
    uint8_t reserved;
    int32_t last_temp_c_x10;
    uint32_t sample_age_ms; // since last VALID sample
    uint32_t accepted;
    uint32_t duplicates;
    uint32_t invalid;
    uint32_t trips;
    uint32_t last_seq;
};

struct StatusReply {
    int32_t status;
    uint32_t uptime_ms;
    uint32_t stale_ms;
    int32_t trip_c_x10;
    int32_t rearm_max_c_x10;
    uint16_t heartbeat;
    uint8_t serial_mode;     // 0 none, 1 device, 2 fifo
    uint8_t uno_mode;        // 'B','R','T' or '?'
    uint8_t uno_relay1;
    uint8_t uno_relay2;
    uint8_t uno_link_ok;
    uint8_t reserved;
    uint32_t uno_ack_age_ms;
    uint32_t uno_last_rtt_ms;
    uint32_t log_dropped;
    BayStatus bays[kNumBays];
};

union AnyMessage {
    MsgHeader hdr;
    SampleMsg sample;
    BayCommandMsg bay;
    StatusRequestMsg status;
};

inline constexpr std::size_t kMaxMessage = sizeof(AnyMessage);

}  // namespace cs::proto
