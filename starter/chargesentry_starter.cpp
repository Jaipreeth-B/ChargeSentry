// chargesentry_starter.cpp - single-file first run for QNX (VirtualBox or Pi).
//
// C++ version of the build guide's starter: a SIMULATED clock, a 3-second
// stale-data timeout and two bays. No hardware, no other files needed.
//
//   VirtualBox (x86-64): q++ -Vgcc_ntox86_64 -std=c++17 chargesentry_starter.cpp -o chargesentry
//   Pi 4B (AArch64)    : q++ -Vgcc_ntoaarch64le -std=c++17 chargesentry_starter.cpp -o chargesentry
//   Linux check        : g++ -std=c++17 chargesentry_starter.cpp -o chargesentry
//
// Expected story:
//   t=0  both bays report, both start OFF (DISARMED)
//   t=1  operator re-arms both -> ON
//   t=2  Bay 1 reports for the last time
//   t=5  Bay 1 sample is 3 s old -> Bay 1 OFF (STALE_DATA), Bay 2 stays ON
//   t=6  Bay 1 reports again -> still OFF (trip is latched)
//   t=7  operator re-arms Bay 1 -> ON
#include <cstdio>

namespace {

enum class State { Disarmed, On, Tripped };

const char* name(State s) {
    switch (s) {
        case State::Disarmed: return "OFF(disarmed)";
        case State::On: return "ON";
        case State::Tripped: return "OFF(TRIPPED)";
    }
    return "?";
}

struct Bay {
    int id;
    State state = State::Disarmed;
    bool has_sample = false;
    int last_rx_s = 0;
    int last_seq = -1;
    double temp_c = 0;

    void sample(int now, int seq, double t) {
        if (seq <= last_seq) return;  // duplicate / old: no freshness credit
        last_seq = seq;
        has_sample = true;
        last_rx_s = now;
        temp_c = t;
        std::printf("  t=%d bay%d sample seq=%d %.1fC\n", now, id, seq, t);
        if (state == State::On && t >= 50.0) {
            state = State::Tripped;
            std::printf("  t=%d bay%d TRIP over-temperature\n", now, id);
        }
    }
    void check(int now, int stale_s) {
        if (state == State::On && (!has_sample || now - last_rx_s >= stale_s)) {
            state = State::Tripped;
            std::printf("  t=%d bay%d TRIP stale data (last sample %ds ago)\n", now, id, now - last_rx_s);
        }
    }
    void rearm(int now, int stale_s) {
        bool healthy = has_sample && now - last_rx_s < stale_s && temp_c < 45.0;
        if (healthy) state = State::On;
        std::printf("  t=%d bay%d re-arm %s\n", now, id, healthy ? "ACCEPTED" : "REJECTED (inputs not healthy)");
    }
};

}  // namespace

int main() {
    const int stale_s = 3;
    Bay b1{1}, b2{2};
    int seq1 = 0, seq2 = 0;
    std::printf("ChargeSentry starter: simulated clock, stale timeout %d s\n", stale_s);
    for (int t = 0; t <= 9; ++t) {
        if (t <= 2 || t >= 6) b1.sample(t, seq1++, 26.0 + 0.1 * t);  // Bay 1 silent at t=3..5
        b2.sample(t, seq2++, 31.0);                                   // Bay 2 always reports
        if (t == 1) {
            b1.rearm(t, stale_s);
            b2.rearm(t, stale_s);
        }
        if (t == 7) b1.rearm(t, stale_s);
        b1.check(t, stale_s);
        b2.check(t, stale_s);
        std::printf("t=%d  Bay1=%-14s Bay2=%-14s relay cmd=%d/%d\n", t, name(b1.state), name(b2.state),
                    b1.state == State::On, b2.state == State::On);
    }
    return 0;
}
