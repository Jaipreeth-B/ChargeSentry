// cs_ctl - operator console for ChargeSentry.
//
//   cs_ctl status            one status snapshot
//   cs_ctl watch [ms]        status every ms (default 1000) until Ctrl-C
//   cs_ctl rearm 1|2|all     explicit operator re-arm (only if inputs healthy)
//   cs_ctl trip  1|2|all     manual stop (latched until re-arm)
#include <signal.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "chargesentry/args.hpp"
#include "chargesentry/bay_logic.hpp"
#include "chargesentry/clock.hpp"
#include "chargesentry/ipc.hpp"
#include "chargesentry/protocol.hpp"

using namespace cs;

namespace {
volatile sig_atomic_t g_stop = 0;
void onSignal(int) { g_stop = 1; }

int usage() {
    std::fprintf(stderr,
                 "usage: cs_ctl [--name chargesentry] status | watch [ms] | rearm 1|2|all | trip 1|2|all\n");
    return 2;
}

bool parseBay(const std::string& s, uint8_t* bay) {
    if (s == "all" || s == "0") {
        *bay = 0;
        return true;
    }
    if (s == "1" || s == "2") {
        *bay = static_cast<uint8_t>(s[0] - '0');
        return true;
    }
    return false;
}

void printStatus(const proto::StatusReply& st) {
    char t1[16], t2[16];
    std::printf("uptime %.1fs  stale=%ums  trip>=%sC  rearm<%sC  hb=%u  log_dropped=%u\n", st.uptime_ms / 1000.0,
                st.stale_ms, fmtTemp(t1, sizeof(t1), st.trip_c_x10), fmtTemp(t2, sizeof(t2), st.rearm_max_c_x10),
                st.heartbeat, st.log_dropped);
    if (st.serial_mode == 0) {
        std::printf("uno: no serial link configured (--serial none)\n");
    } else {
        std::printf("uno: mode=%c link=%s relays=%d/%d last_ack=%s rtt=%ums\n", st.uno_mode,
                    st.uno_link_ok ? "OK" : "NOT-OK", st.uno_relay1, st.uno_relay2,
                    st.uno_ack_age_ms == UINT32_MAX ? "never" : (std::to_string(st.uno_ack_age_ms) + "ms").c_str(),
                    st.uno_last_rtt_ms);
    }
    std::printf("bay  state     output  source     temp    age(ms)  reason            accepted dup invalid trips\n");
    for (const proto::BayStatus& b : st.bays) {
        char t[16] = "-";
        if (b.has_sample) fmtTemp(t, sizeof(t), b.last_temp_c_x10);
        char age[16] = "-";
        if (b.sample_age_ms != UINT32_MAX) std::snprintf(age, sizeof(age), "%u", b.sample_age_ms);
        std::printf("%-4u %-9s %-7s %-10s %-7s %-8s %-17s %-8u %-3u %-7u %u%s\n", b.bay,
                    bayStateName(static_cast<BayState>(b.state)), b.output_on ? "ON" : "off",
                    proto::sourceName(static_cast<proto::Source>(b.source)), t, age,
                    faultName(static_cast<Fault>(b.fault)), b.accepted, b.duplicates, b.invalid, b.trips,
                    b.monitor_failed ? "  [monitor FAILED]" : "");
    }
}
}  // namespace

int main(int argc, char** argv) {
    Args args(argc, argv);
    const auto& pos = args.positional();
    if (pos.empty()) return usage();
    std::string service = args.str("name", proto::kServiceName);

    ipc::Client c;
    std::string err;
    if (!c.connect(service.c_str(), err)) {
        std::fprintf(stderr, "cs_ctl: %s\n", err.c_str());
        return 1;
    }
    const std::string& cmd = pos[0];

    if (cmd == "status" || cmd == "watch") {
        uint32_t period = cmd == "watch" && pos.size() > 1 ? static_cast<uint32_t>(std::atoi(pos[1].c_str())) : 1000;
        if (period < 100) period = 100;
        signal(SIGINT, onSignal);
        do {
            proto::StatusRequestMsg m{};
            m.hdr.type = proto::kMsgStatus;
            m.hdr.version = proto::kVersion;
            proto::StatusReply st{};
            int rc = c.send(&m, sizeof(m), &st, sizeof(st), 1000);
            if (rc != 0) {
                std::fprintf(stderr, "cs_ctl: status failed: %s\n", std::strerror(rc));
                return 1;
            }
            if (cmd == "watch") std::printf("\n");
            printStatus(st);
            std::fflush(stdout);
            if (cmd == "watch") sleepMs(period);
        } while (cmd == "watch" && !g_stop);
        return 0;
    }

    if ((cmd == "rearm" || cmd == "trip") && pos.size() == 2) {
        proto::BayCommandMsg m{};
        if (!parseBay(pos[1], &m.bay)) return usage();
        m.hdr.type = cmd == "rearm" ? proto::kMsgRearm : proto::kMsgManualTrip;
        m.hdr.version = proto::kVersion;
        proto::Reply rep{};
        int rc = c.send(&m, sizeof(m), &rep, sizeof(rep), 1000);
        if (rc != 0) {
            std::fprintf(stderr, "cs_ctl: %s failed: %s\n", cmd.c_str(), std::strerror(rc));
            return 1;
        }
        std::printf("%s\n", rep.text);
        return rep.status == 0 ? 0 : 3;
    }
    return usage();
}
