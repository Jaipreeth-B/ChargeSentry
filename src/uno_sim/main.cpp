// cs_uno_sim - runs the Uno's watchdog firmware logic (the SAME
// UnoWatchdogCore.h compiled for the Uno) on QNX/Linux, talking to the
// isolator over the FIFO link. Use it in the VirtualBox target before the
// real Uno exists, and in the automated acceptance tests.
//
//   cs_uno_sim --link fifo:/tmp/cs_uno [--timeout-ms 1000] [--state-file F]
//
// Prints every relay change ("LED1 ON", "LED2 OFF") with a timestamp; the
// optional state file always holds "<r1> <r2> <mode>".
#include <signal.h>
#include <unistd.h>

#include <cstdio>
#include <string>

#include "UnoWatchdogCore.h"
#include "chargesentry/args.hpp"
#include "chargesentry/clock.hpp"
#include "chargesentry/serial_link.hpp"

using namespace cs;

namespace {
volatile sig_atomic_t g_stop = 0;
void onSignal(int) { g_stop = 1; }

void writeState(const std::string& path, const WatchdogCore& w) {
    if (path.empty()) return;
    std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "w");
    if (!f) return;
    std::fprintf(f, "%d %d %c\n", w.relay1(), w.relay2(), static_cast<char>(w.mode()));
    std::fclose(f);
    std::rename(tmp.c_str(), path.c_str());
}
}  // namespace

int main(int argc, char** argv) {
    Args args(argc, argv);
    const std::string spec = args.str("link", "fifo:/tmp/cs_uno");
    const uint32_t timeout = static_cast<uint32_t>(args.num("timeout-ms", 1000));
    const std::string state_file = args.str("state-file", "");
    struct sigaction sa {};
    sa.sa_handler = onSignal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    signal(SIGPIPE, SIG_IGN);

    SerialLink link;
    std::string err;
    if (!link.open(spec, 115200, false, err)) {
        std::fprintf(stderr, "cs_uno_sim: %s\n", err.c_str());
        return 1;
    }
    WatchdogCore core(timeout);
    const uint64_t t0 = monoMs();
    auto ms = [&] { return static_cast<uint32_t>(monoMs() - t0); };
    std::printf("cs_uno_sim: link %s, heartbeat timeout %u ms, both relays OFF (mode B)\n", spec.c_str(), timeout);
    std::fflush(stdout);
    writeState(state_file, core);

    bool r1 = false, r2 = false;
    char mode = static_cast<char>(core.mode());
    char line[64];
    std::size_t len = 0;
    uint32_t last_status = 0;
    char buf[128];

    auto report = [&](const char* why) {
        if (core.relay1() != r1) std::printf("[uno %7u ms] LED1 %s (%s)\n", ms(), core.relay1() ? "ON" : "OFF", why);
        if (core.relay2() != r2) std::printf("[uno %7u ms] LED2 %s (%s)\n", ms(), core.relay2() ? "ON" : "OFF", why);
        if (static_cast<char>(core.mode()) != mode)
            std::printf("[uno %7u ms] mode %c -> %c\n", ms(), mode, static_cast<char>(core.mode()));
        bool changed = core.relay1() != r1 || core.relay2() != r2 || static_cast<char>(core.mode()) != mode;
        r1 = core.relay1();
        r2 = core.relay2();
        mode = static_cast<char>(core.mode());
        if (changed) {
            writeState(state_file, core);
            std::fflush(stdout);
        }
    };

    while (!g_stop) {
        long n = link.read(buf, sizeof(buf), 5);
        for (long i = 0; i < n; ++i) {
            char c = buf[i];
            if (c == '\r') continue;
            if (c != '\n') {
                if (len < sizeof(line) - 1) line[len++] = c;
                continue;
            }
            line[len] = '\0';
            Command cmd;
            if (parseCommand(line, len, &cmd)) {
                CommandResult r = core.onCommand(cmd, ms());
                report(r == CMD_BLOCKED ? "ON blocked until OFF/OFF handshake" : "command");
                if (r != CMD_DUPLICATE) {
                    char out[32];
                    std::size_t k = formatAck(out, sizeof(out), cmd.hb, core.relay1(), core.relay2(), core.mode());
                    link.write(out, k);
                }
            } else {
                core.onRejectedFrame();
            }
            len = 0;
        }
        if (core.tick(ms())) {
            std::printf("[uno %7u ms] WATCHDOG: no fresh heartbeat for %u ms -> releasing both relays\n", ms(),
                        timeout);
            report("heartbeat timeout");
            char out[40];
            std::size_t k = formatStatus(out, sizeof(out), core);
            link.write(out, k);
        }
        if (ms() - last_status >= 1000) {
            last_status = ms();
            char out[40];
            std::size_t k = formatStatus(out, sizeof(out), core);
            link.write(out, k);
        }
    }
    return 0;
}
