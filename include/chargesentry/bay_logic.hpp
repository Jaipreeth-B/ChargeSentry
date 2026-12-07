// bay_logic.hpp - the per-bay isolation decision, free of any OS calls.
//
// Pure state machine, driven by (sample, tick, operator) inputs with an
// explicit "now" in milliseconds. Used unchanged by the QNX isolator, the
// single-file starter scenario and the unit tests.
//
//   DISARMED --rearm(healthy)--> ON --fault--> TRIPPED --rearm(healthy)--> ON
//
// * A bay starts DISARMED: nothing is powered until an operator re-arms it.
// * Faults (stale data, over-temperature, invalid streak, monitor failure,
//   Uno watchdog/link loss, manual stop) latch the bay in TRIPPED.
// * A new valid sample NEVER clears a trip by itself; re-arm is accepted only
//   when inputs are healthy right now (fresh valid sample, temperature below
//   the re-arm threshold, monitor healthy).
// * Freshness is judged on the isolator's receive time. Duplicate or
//   out-of-order sequence numbers do not refresh it.
#pragma once

#include <cstdint>
#include <vector>

#include "protocol.hpp"

namespace cs {

enum class BayState : uint8_t { Disarmed = 0, On = 1, Tripped = 2 };

enum class Fault : uint8_t {
    None = 0,
    ControllerStart = 1,  // initial DISARMED state
    StaleData = 2,
    OverTemp = 3,
    InvalidStreak = 4,
    ManualStop = 5,
    MonitorFailed = 6,
    UnoWatchdog = 7,      // Uno reported it tripped / refused ON
    UnoLinkLost = 8       // no acknowledgement from the Uno
};

const char* bayStateName(BayState s);
const char* faultName(Fault f);

struct LogicConfig {
    uint32_t stale_ms = 3000;          // max age of last valid sample
    int32_t trip_c_x10 = 500;          // trip at or above 50.0 C
    int32_t rearm_max_c_x10 = 450;     // re-arm only below 45.0 C (hysteresis)
    uint32_t invalid_streak = 3;       // consecutive invalid samples -> trip
    int32_t min_plausible_c_x10 = -200;
    int32_t max_plausible_c_x10 = 1000;
};

struct SampleIn {
    uint32_t session = 0;
    uint32_t seq = 0;
    int32_t temp_c_x10 = 0;
    bool valid = false;
    proto::Source source = proto::Source::Unknown;
};

enum class SampleVerdict : uint8_t {
    Accepted,
    AcceptedNewSession,
    Duplicate,
    OutOfOrder,
    Invalid,
    Implausible
};
const char* verdictName(SampleVerdict v);

enum class EventKind : uint8_t {
    Trip,
    Rearmed,
    RearmRejected,
    NewSession,
    SampleRejected,
    MonitorHealth
};
const char* eventKindName(EventKind k);

struct Event {
    uint64_t t_ms = 0;
    int bay = 0;
    EventKind kind = EventKind::Trip;
    Fault fault = Fault::None;
    proto::Source source = proto::Source::Unknown;
    int32_t temp_c_x10 = 0;
    bool has_temp = false;
    uint32_t elapsed_ms = 0;  // Trip: time since last valid sample
    const char* detail = "";
};

using EventSink = std::vector<Event>;

class Bay {
public:
    Bay(int id, const LogicConfig& cfg) : id_(id), cfg_(cfg) {}

    SampleVerdict onSample(const SampleIn& s, uint64_t now_ms, EventSink& ev);
    void onTick(uint64_t now_ms, EventSink& ev);
    // Returns true when the bay is (now) ON.
    bool rearm(uint64_t now_ms, EventSink& ev, const char** why_not, bool external_ok = true,
               const char* external_reason = "");
    void trip(Fault f, uint64_t now_ms, EventSink& ev, const char* detail = "");
    void setMonitorHealthy(bool healthy, uint64_t now_ms, EventSink& ev);

    bool output() const { return state_ == BayState::On; }
    BayState state() const { return state_; }
    Fault fault() const { return fault_; }
    int id() const { return id_; }
    bool hasValidSample() const { return has_valid_; }
    int32_t lastTemp() const { return last_temp_; }
    proto::Source lastSource() const { return last_source_; }
    uint32_t ageMs(uint64_t now_ms) const;
    bool monitorFailed() const { return monitor_failed_; }
    uint32_t lastSeq() const { return last_seq_; }
    uint32_t accepted() const { return accepted_; }
    uint32_t duplicates() const { return duplicates_; }
    uint32_t invalid() const { return invalid_total_; }
    uint32_t trips() const { return trips_; }
    // Healthy enough to be re-armed right now?
    bool healthy(uint64_t now_ms, const char** why_not) const;

private:
    int id_;
    LogicConfig cfg_;
    BayState state_ = BayState::Disarmed;
    Fault fault_ = Fault::ControllerStart;
    bool has_session_ = false;
    uint32_t session_ = 0;
    uint32_t last_seq_ = 0;
    bool has_valid_ = false;
    uint64_t last_valid_rx_ms_ = 0;
    int32_t last_temp_ = 0;
    proto::Source last_source_ = proto::Source::Unknown;
    uint32_t invalid_run_ = 0;
    bool monitor_failed_ = false;
    uint32_t accepted_ = 0, duplicates_ = 0, invalid_total_ = 0, trips_ = 0;
};

}  // namespace cs
