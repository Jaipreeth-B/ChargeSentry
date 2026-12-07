#include "chargesentry/bay_logic.hpp"

namespace cs {

const char* bayStateName(BayState s) {
    switch (s) {
        case BayState::Disarmed: return "DISARMED";
        case BayState::On: return "ON";
        case BayState::Tripped: return "TRIPPED";
    }
    return "?";
}

const char* faultName(Fault f) {
    switch (f) {
        case Fault::None: return "NONE";
        case Fault::ControllerStart: return "CONTROLLER_START";
        case Fault::StaleData: return "STALE_DATA";
        case Fault::OverTemp: return "OVER_TEMP";
        case Fault::InvalidStreak: return "INVALID_STREAK";
        case Fault::ManualStop: return "MANUAL_STOP";
        case Fault::MonitorFailed: return "MONITOR_FAILED";
        case Fault::UnoWatchdog: return "UNO_WATCHDOG";
        case Fault::UnoLinkLost: return "UNO_LINK_LOST";
    }
    return "?";
}

const char* verdictName(SampleVerdict v) {
    switch (v) {
        case SampleVerdict::Accepted: return "accepted";
        case SampleVerdict::AcceptedNewSession: return "accepted-new-session";
        case SampleVerdict::Duplicate: return "duplicate";
        case SampleVerdict::OutOfOrder: return "out-of-order";
        case SampleVerdict::Invalid: return "invalid";
        case SampleVerdict::Implausible: return "implausible";
    }
    return "?";
}

const char* eventKindName(EventKind k) {
    switch (k) {
        case EventKind::Trip: return "TRIP";
        case EventKind::Rearmed: return "REARMED";
        case EventKind::RearmRejected: return "REARM_REJECTED";
        case EventKind::NewSession: return "NEW_SESSION";
        case EventKind::SampleRejected: return "SAMPLE_REJECTED";
        case EventKind::MonitorHealth: return "MONITOR_HEALTH";
    }
    return "?";
}

uint32_t Bay::ageMs(uint64_t now_ms) const {
    if (!has_valid_) return UINT32_MAX;
    uint64_t age = now_ms >= last_valid_rx_ms_ ? now_ms - last_valid_rx_ms_ : 0;
    return age > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(age);
}

SampleVerdict Bay::onSample(const SampleIn& s, uint64_t now_ms, EventSink& ev) {
    SampleVerdict verdict = SampleVerdict::Accepted;

    if (!has_session_ || s.session != session_) {
        bool had = has_session_;
        has_session_ = true;
        session_ = s.session;
        last_seq_ = s.seq;
        verdict = SampleVerdict::AcceptedNewSession;
        if (had) {
            Event e;
            e.t_ms = now_ms;
            e.bay = id_;
            e.kind = EventKind::NewSession;
            e.source = s.source;
            e.detail = "producer restarted (new session id)";
            ev.push_back(e);
        }
    } else if (s.seq == last_seq_) {
        ++duplicates_;
        return SampleVerdict::Duplicate;  // never refreshes freshness
    } else if (s.seq < last_seq_) {
        ++duplicates_;
        return SampleVerdict::OutOfOrder;
    } else {
        last_seq_ = s.seq;
    }

    last_source_ = s.source;
    bool plausible = s.temp_c_x10 >= cfg_.min_plausible_c_x10 && s.temp_c_x10 <= cfg_.max_plausible_c_x10;
    if (!s.valid || !plausible) {
        ++invalid_total_;
        ++invalid_run_;
        if (state_ == BayState::On && invalid_run_ >= cfg_.invalid_streak) {
            trip(Fault::InvalidStreak, now_ms, ev, s.valid ? "implausible readings" : "sensor reported invalid");
        }
        return s.valid ? SampleVerdict::Implausible : SampleVerdict::Invalid;
    }

    invalid_run_ = 0;
    ++accepted_;
    has_valid_ = true;
    last_valid_rx_ms_ = now_ms;
    last_temp_ = s.temp_c_x10;

    if (state_ == BayState::On && s.temp_c_x10 >= cfg_.trip_c_x10) {
        trip(Fault::OverTemp, now_ms, ev, "temperature at or above trip limit");
    }
    return verdict;
}

void Bay::onTick(uint64_t now_ms, EventSink& ev) {
    if (state_ != BayState::On) return;
    if (!has_valid_ || now_ms - last_valid_rx_ms_ >= cfg_.stale_ms) {
        trip(Fault::StaleData, now_ms, ev, "no fresh valid sample within stale window");
    }
}

void Bay::trip(Fault f, uint64_t now_ms, EventSink& ev, const char* detail) {
    // Already TRIPPED: keep the FIRST cause (what the operator must fix).
    if (state_ == BayState::Tripped) return;
    bool was_on = state_ == BayState::On;
    // ON -> TRIPPED is a real trip (counted). DISARMED -> TRIPPED just latches
    // a reason (e.g. monitor failed before the bay was ever armed).
    state_ = BayState::Tripped;
    fault_ = f;
    if (was_on) ++trips_;
    Event e;
    e.t_ms = now_ms;
    e.bay = id_;
    e.kind = EventKind::Trip;
    e.fault = f;
    e.source = last_source_;
    e.has_temp = has_valid_;
    e.temp_c_x10 = last_temp_;
    e.elapsed_ms = ageMs(now_ms);
    e.detail = was_on ? detail : "already off; reason latched";
    ev.push_back(e);
}

bool Bay::healthy(uint64_t now_ms, const char** why_not) const {
    const char* reason = nullptr;
    if (monitor_failed_) {
        reason = "bay monitor marked failed by supervisor";
    } else if (!has_valid_) {
        reason = "no valid sample received yet";
    } else if (now_ms - last_valid_rx_ms_ >= cfg_.stale_ms) {
        reason = "last valid sample is stale";
    } else if (invalid_run_ > 0) {
        reason = "most recent sample was invalid";
    } else if (last_temp_ >= cfg_.rearm_max_c_x10) {
        reason = "temperature not below re-arm threshold";
    }
    if (why_not) *why_not = reason ? reason : "";
    return reason == nullptr;
}

bool Bay::rearm(uint64_t now_ms, EventSink& ev, const char** why_not, bool external_ok,
                const char* external_reason) {
    const char* reason = "";
    if (state_ == BayState::On) {
        if (why_not) *why_not = "already ON";
        return true;
    }
    bool ok = healthy(now_ms, &reason);
    if (ok && !external_ok) {
        ok = false;
        reason = external_reason;
    }
    Event e;
    e.t_ms = now_ms;
    e.bay = id_;
    e.source = last_source_;
    e.has_temp = has_valid_;
    e.temp_c_x10 = last_temp_;
    e.fault = fault_;
    if (!ok) {
        e.kind = EventKind::RearmRejected;
        e.detail = reason;
        ev.push_back(e);
        if (why_not) *why_not = reason;
        return false;
    }
    state_ = BayState::On;
    fault_ = Fault::None;
    e.kind = EventKind::Rearmed;
    e.detail = "operator re-arm accepted";
    ev.push_back(e);
    if (why_not) *why_not = "";
    return true;
}

void Bay::setMonitorHealthy(bool healthy_now, uint64_t now_ms, EventSink& ev) {
    if (monitor_failed_ == !healthy_now) return;
    monitor_failed_ = !healthy_now;
    Event e;
    e.t_ms = now_ms;
    e.bay = id_;
    e.kind = EventKind::MonitorHealth;
    e.detail = healthy_now ? "monitor healthy" : "monitor failed repeatedly";
    ev.push_back(e);
    if (!healthy_now) trip(Fault::MonitorFailed, now_ms, ev, "supervisor gave up restarting monitor");
}

}  // namespace cs
