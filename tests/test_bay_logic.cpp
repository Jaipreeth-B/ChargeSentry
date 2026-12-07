#include "chargesentry/bay_logic.hpp"
#include "check.hpp"

using namespace cs;
using proto::Source;

namespace {
SampleIn S(uint32_t seq, int32_t t, bool valid = true, uint32_t session = 7) {
    SampleIn s;
    s.session = session;
    s.seq = seq;
    s.temp_c_x10 = t;
    s.valid = valid;
    s.source = Source::Physical;
    return s;
}
bool hasTrip(const EventSink& ev, Fault f) {
    for (const auto& e : ev)
        if (e.kind == EventKind::Trip && e.fault == f) return true;
    return false;
}
}  // namespace

TEST(starts_disarmed_and_needs_rearm) {
    LogicConfig c;
    Bay b(1, c);
    EventSink ev;
    CHECK(b.state() == BayState::Disarmed);
    CHECK(!b.output());
    const char* why = "";
    CHECK(!b.rearm(0, ev, &why));  // no sample yet
    b.onSample(S(0, 250), 100, ev);
    CHECK(!b.output());  // a sample alone never powers a bay
    CHECK(b.rearm(200, ev, &why));
    CHECK(b.output());
}

// Mirrors the build guide's starter story in milliseconds.
TEST(guide_scenario_stale_isolates_only_bay1) {
    LogicConfig c;
    c.stale_ms = 3000;
    Bay b1(1, c), b2(2, c);
    EventSink ev;
    const char* why;
    uint32_t s1 = 0, s2 = 0;
    for (int t = 0; t <= 9; ++t) {
        uint64_t now = static_cast<uint64_t>(t) * 1000;
        if (t <= 2 || t >= 6) b1.onSample(S(s1++, 260), now, ev);
        b2.onSample(S(s2++, 310, true, 9), now, ev);
        if (t == 1) {
            CHECK(b1.rearm(now, ev, &why));
            CHECK(b2.rearm(now, ev, &why));
        }
        if (t == 7) CHECK(b1.rearm(now, ev, &why));
        b1.onTick(now, ev);
        b2.onTick(now, ev);
        if (t == 4) CHECK(b1.output());
        if (t == 5) {
            CHECK(!b1.output());
            CHECK(b1.fault() == Fault::StaleData);
            CHECK(b2.output());
        }
        if (t == 6) CHECK(!b1.output());  // latched despite fresh sample
        if (t >= 7) CHECK(b1.output());
    }
    CHECK(b2.output());
    CHECK(b1.trips() == 1 && b2.trips() == 0);
}

TEST(duplicates_and_out_of_order_do_not_refresh) {
    LogicConfig c;
    c.stale_ms = 1000;
    Bay b(1, c);
    EventSink ev;
    const char* why;
    b.onSample(S(5, 250), 0, ev);
    CHECK(b.rearm(0, ev, &why));
    CHECK(b.onSample(S(5, 250), 600, ev) == SampleVerdict::Duplicate);
    CHECK(b.onSample(S(4, 250), 700, ev) == SampleVerdict::OutOfOrder);
    b.onTick(1000, ev);
    CHECK(!b.output());
    CHECK(b.fault() == Fault::StaleData);
    CHECK(b.duplicates() == 2);
}

TEST(new_session_accepted_after_producer_reboot) {
    LogicConfig c;
    Bay b(1, c);
    EventSink ev;
    b.onSample(S(100, 250, true, 1), 0, ev);
    CHECK(b.onSample(S(0, 251, true, 2), 500, ev) == SampleVerdict::AcceptedNewSession);
    CHECK(b.lastSeq() == 0);
    CHECK(b.ageMs(500) == 0);
}

TEST(over_temperature_trips_and_hysteresis_on_rearm) {
    LogicConfig c;  // trip 50.0, rearm < 45.0
    Bay b(2, c);
    EventSink ev;
    const char* why;
    b.onSample(S(0, 310), 0, ev);
    CHECK(b.rearm(0, ev, &why));
    b.onSample(S(1, 720), 100, ev);
    CHECK(!b.output());
    CHECK(hasTrip(ev, Fault::OverTemp));
    b.onSample(S(2, 470), 200, ev);  // below trip but not below re-arm limit
    CHECK(!b.rearm(200, ev, &why));
    b.onSample(S(3, 440), 300, ev);
    CHECK(b.rearm(300, ev, &why));
}

TEST(invalid_streak_trips_and_blocks_rearm) {
    LogicConfig c;
    c.invalid_streak = 3;
    Bay b(1, c);
    EventSink ev;
    const char* why;
    b.onSample(S(0, 250), 0, ev);
    CHECK(b.rearm(0, ev, &why));
    b.onSample(S(1, 0, false), 100, ev);
    b.onSample(S(2, 0, false), 200, ev);
    CHECK(b.output());
    b.onSample(S(3, 0, false), 300, ev);
    CHECK(!b.output());
    CHECK(b.fault() == Fault::InvalidStreak);
    CHECK(!b.rearm(350, ev, &why));  // last sample invalid
    b.onSample(S(4, 9999), 400, ev); // implausible counts as invalid
    CHECK(!b.rearm(450, ev, &why));
    b.onSample(S(5, 250), 500, ev);
    CHECK(b.rearm(550, ev, &why));
}

TEST(monitor_failed_latches_and_blocks_rearm) {
    LogicConfig c;
    Bay b(1, c);
    EventSink ev;
    const char* why;
    b.onSample(S(0, 250), 0, ev);
    CHECK(b.rearm(0, ev, &why));
    b.setMonitorHealthy(false, 10, ev);
    CHECK(!b.output());
    CHECK(b.fault() == Fault::MonitorFailed);
    b.onSample(S(1, 250), 20, ev);
    CHECK(!b.rearm(30, ev, &why));
    b.setMonitorHealthy(true, 40, ev);
    CHECK(b.rearm(50, ev, &why));
}

TEST(external_veto_blocks_rearm) {
    LogicConfig c;
    Bay b(1, c);
    EventSink ev;
    const char* why = "";
    b.onSample(S(0, 250), 0, ev);
    CHECK(!b.rearm(10, ev, &why, false, "Uno link silent"));
    CHECK(!b.output());
    CHECK(why[0] == 'U');
}

TEST(trip_elapsed_reports_sample_age) {
    LogicConfig c;
    c.stale_ms = 3000;
    Bay b(1, c);
    EventSink ev;
    const char* why;
    b.onSample(S(0, 250), 1000, ev);
    CHECK(b.rearm(1000, ev, &why));
    ev.clear();
    b.onTick(4100, ev);
    CHECK(ev.size() == 1 && ev[0].elapsed_ms == 3100);
}

int main() {
    RUN(starts_disarmed_and_needs_rearm);
    RUN(guide_scenario_stale_isolates_only_bay1);
    RUN(duplicates_and_out_of_order_do_not_refresh);
    RUN(new_session_accepted_after_producer_reboot);
    RUN(over_temperature_trips_and_hysteresis_on_rearm);
    RUN(invalid_streak_trips_and_blocks_rearm);
    RUN(monitor_failed_latches_and_blocks_rearm);
    RUN(external_veto_blocks_rearm);
    RUN(trip_elapsed_reports_sample_age);
    return finish();
}
