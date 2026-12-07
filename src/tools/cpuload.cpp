// cs_cpuload - generate CPU load for the "Pi under load" timing trials.
//
//   cs_cpuload [--threads 4] [--prio 10] [--seconds 0 (= until Ctrl-C)]
//
// At the default priority 10 the load competes with logging/dashboard work
// but stays below cs_isolator (priority 30), which is exactly what the
// priority design should demonstrate. Try --prio 40 to see what happens when
// a runaway task outranks the isolator: the Uno watchdog still cuts off.
#include <signal.h>

#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

#include "chargesentry/args.hpp"
#include "chargesentry/clock.hpp"
#include "chargesentry/sched.hpp"

namespace {
std::atomic<bool> g_run{true};
void onSignal(int) { g_run = false; }
}  // namespace

int main(int argc, char** argv) {
    cs::Args args(argc, argv);
    const long threads = args.num("threads", 4);
    const int prio = static_cast<int>(args.num("prio", 10));
    const long seconds = args.num("seconds", 0);
    signal(SIGINT, onSignal);
    signal(SIGTERM, onSignal);
    std::vector<std::thread> pool;
    std::atomic<unsigned long long> spins{0};
    for (long i = 0; i < threads; ++i) {
        pool.emplace_back([&] {
            std::string err;
            if (!cs::setCurrentThreadPriority(prio, &err)) std::fprintf(stderr, "cs_cpuload: %s\n", err.c_str());
            unsigned long long local = 0;
            volatile double x = 1.0;
            while (g_run) {
                for (int k = 0; k < 100000; ++k) x = x * 1.0000001 + 0.0000001;
                ++local;
            }
            spins += local;
        });
    }
    std::printf("cs_cpuload: %ld busy threads at priority %d%s\n", threads, prio, seconds ? "" : " (Ctrl-C to stop)");
    std::fflush(stdout);
    uint64_t end = cs::monoMs() + static_cast<uint64_t>(seconds) * 1000;
    while (g_run && (seconds == 0 || cs::monoMs() < end)) cs::sleepMs(200);
    g_run = false;
    for (auto& t : pool) t.join();
    std::printf("cs_cpuload: done (%llu work blocks)\n", spins.load());
    return 0;
}
