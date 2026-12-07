// cs_bay2_sim - Bay 2 monitor (SIMULATED input).
//
// Generates numbered temperature samples on its OWN periodic timer
// (clock_nanosleep TIMER_ABSTIME on CLOCK_MONOTONIC) and its own connection
// to the isolator, so it keeps running whatever happens to Bay 1.
//
// Live fault injection (QNX: `slay -s USR1 cs_bay2_sim`, Linux: `pkill -USR1`):
//   SIGUSR1  inject --high-count samples at --high-c (over-temperature test)
//   SIGUSR2  toggle "stalled": keep running but stop sending (stale test)
#include <signal.h>
#include <unistd.h>

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <ctime>

#include "chargesentry/args.hpp"
#include "chargesentry/clock.hpp"
#include "chargesentry/monitor_client.hpp"

using namespace cs;

namespace {
volatile sig_atomic_t g_stop = 0;
volatile sig_atomic_t g_inject = 0;
volatile sig_atomic_t g_stall_toggle = 0;
void onStop(int) { g_stop = 1; }
void onUsr1(int) { g_inject = 1; }
void onUsr2(int) { g_stall_toggle = 1; }

void addMs(timespec& t, uint32_t ms) {
    t.tv_nsec += static_cast<long>(ms % 1000) * 1000000L;
    t.tv_sec += ms / 1000 + t.tv_nsec / 1000000000L;
    t.tv_nsec %= 1000000000L;
}
}  // namespace

int main(int argc, char** argv) {
    Args args(argc, argv);
    if (args.has("help")) {
        std::printf(
            "cs_bay2_sim [--bay 2] [--period-ms 1000] [--base-c 31.0] [--swing-c 1.5]\n"
            "            [--high-c 72.0] [--high-count 5] [--inject-at-seq N] [--stall-at-seq N]\n"
            "            [--invalid-at-seq N] [--name chargesentry] [--quiet]\n"
            "  SIGUSR1: inject high temperature   SIGUSR2: toggle stall\n");
        return 0;
    }
    const uint8_t bay = static_cast<uint8_t>(args.num("bay", 2));
    const uint32_t period = static_cast<uint32_t>(args.num("period-ms", 1000));
    const double base = args.real("base-c", 31.0);
    const double swing = args.real("swing-c", 1.5);
    const double high = args.real("high-c", 72.0);
    const long high_count = args.num("high-count", 5);
    const long inject_at = args.num("inject-at-seq", -1);
    const long stall_at = args.num("stall-at-seq", -1);
    const long invalid_at = args.num("invalid-at-seq", -1);
    const bool quiet = args.has("quiet");
    MonitorClient iso(args.str("name", proto::kServiceName));

    struct sigaction sa {};
    sigemptyset(&sa.sa_mask);
    sa.sa_handler = onStop;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    sa.sa_handler = onUsr1;
    sigaction(SIGUSR1, &sa, nullptr);
    sa.sa_handler = onUsr2;
    sigaction(SIGUSR2, &sa, nullptr);

    const uint32_t session = static_cast<uint32_t>(::getpid()) * 2654435761u ^ static_cast<uint32_t>(monoUs());
    std::printf("cs_bay2_sim: bay %u SIMULATED, period %u ms, session %08X (pid %d)\n", bay, period, session,
                static_cast<int>(::getpid()));
    std::fflush(stdout);

    uint32_t seq = 0;
    long high_left = 0;
    bool stalled = false;
    timespec next{};
    clock_gettime(CLOCK_MONOTONIC, &next);

    while (!g_stop) {
        if (g_inject || (inject_at >= 0 && static_cast<long>(seq) == inject_at)) {
            g_inject = 0;
            high_left = high_count;
            std::printf("cs_bay2_sim: INJECTING %ld high samples at %.1f C\n", high_count, high);
        }
        if (g_stall_toggle || (stall_at >= 0 && static_cast<long>(seq) == stall_at && !stalled)) {
            g_stall_toggle = 0;
            stalled = !stalled;
            std::printf("cs_bay2_sim: %s\n", stalled ? "STALLED (not sending)" : "resumed sending");
        }

        double t = base + swing * std::sin(seq / 8.0);
        if (high_left > 0) {
            t = high;
            --high_left;
        }
        bool valid = !(invalid_at >= 0 && static_cast<long>(seq) == invalid_at);
        int32_t tx10 = static_cast<int32_t>(std::lround(t * 10.0));
        if (!stalled) {
            iso.send(makeSample(bay, proto::Source::Simulated, session, seq, tx10, valid));
            if (!quiet) {
                char tb[16];
                std::printf("bay%u SIMULATED seq=%u temp=%s valid=%d\n", bay, seq, fmtTemp(tb, sizeof(tb), tx10),
                            valid);
            }
        }
        std::fflush(stdout);
        ++seq;

        addMs(next, period);
        while (!g_stop && !g_inject && !g_stall_toggle) {
            int rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, nullptr);
            if (rc == 0) break;
            if (rc != EINTR) break;
        }
    }
    return 0;
}
