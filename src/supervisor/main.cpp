// cs_supervisor - starts the bay monitors and restarts them if they exit.
//
//   cs_supervisor --bay1 "./cs_bay1_net --port 5005" --bay2 "./cs_bay2_sim"
//                 [--max-restarts 3] [--window-ms 60000] [--backoff-ms 1000]
//
// A monitor that dies more than --max-restarts times inside --window-ms is
// NOT restarted again: the supervisor reports it to the isolator, which keeps
// that bay tripped (MONITOR_FAILED) and rejects re-arm. Restarting a monitor
// never re-energises a bay by itself - the trip stays latched until an
// operator re-arms it with healthy inputs.
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "chargesentry/args.hpp"
#include "chargesentry/clock.hpp"
#include "chargesentry/ipc.hpp"
#include "chargesentry/protocol.hpp"

extern char** environ;

using namespace cs;

namespace {
volatile sig_atomic_t g_stop = 0;
void onSignal(int) { g_stop = 1; }

struct Child {
    int bay = 0;
    std::vector<std::string> argv;
    pid_t pid = -1;
    bool given_up = false;
    std::deque<uint64_t> exits;
    uint64_t restart_at = 0;
};

std::vector<std::string> split(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == ' ' || c == '\t') {
            if (!cur.empty()) out.push_back(cur), cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

pid_t spawnChild(const std::vector<std::string>& args) {
    std::vector<char*> av;
    for (const auto& a : args) av.push_back(const_cast<char*>(a.c_str()));
    av.push_back(nullptr);
    pid_t pid = -1;
    // Plain posix_spawnp: the QNX-specific SETCWD/SETCONTAINERID flags are
    // avoided (QNX SDP 8.0 known issue 3026493).
    int rc = posix_spawnp(&pid, av[0], nullptr, nullptr, av.data(), environ);
    if (rc != 0) {
        std::fprintf(stderr, "cs_supervisor: spawn %s failed: %s\n", av[0], std::strerror(rc));
        return -1;
    }
    return pid;
}

void notifyIsolator(const std::string& service, int bay, bool healthy) {
    ipc::Client c;
    std::string err;
    if (!c.connect(service.c_str(), err)) {
        std::fprintf(stderr, "cs_supervisor: cannot reach isolator: %s\n", err.c_str());
        return;
    }
    proto::BayCommandMsg m{};
    m.hdr.type = proto::kMsgMonitorHealth;
    m.hdr.version = proto::kVersion;
    m.bay = static_cast<uint8_t>(bay);
    m.arg = healthy ? 1 : 0;
    proto::Reply rep{};
    int rc = c.send(&m, sizeof(m), &rep, sizeof(rep), 1000);
    if (rc != 0) std::fprintf(stderr, "cs_supervisor: health report failed: %s\n", std::strerror(rc));
}
}  // namespace

int main(int argc, char** argv) {
    Args args(argc, argv);
    if (!args.has("bay1") && !args.has("bay2")) {
        std::fprintf(stderr,
                     "usage: cs_supervisor --bay1 \"<cmd>\" --bay2 \"<cmd>\" [--max-restarts 3] "
                     "[--window-ms 60000] [--backoff-ms 1000] [--name chargesentry]\n");
        return 2;
    }
    const long max_restarts = args.num("max-restarts", 3);
    const uint64_t window = static_cast<uint64_t>(args.num("window-ms", 60000));
    const uint64_t backoff = static_cast<uint64_t>(args.num("backoff-ms", 1000));
    const std::string service = args.str("name", proto::kServiceName);

    struct sigaction sa {};
    sa.sa_handler = onSignal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);

    std::vector<Child> kids;
    for (int bay = 1; bay <= 2; ++bay) {
        std::string key = "bay" + std::to_string(bay);
        if (!args.has(key.c_str())) continue;
        Child c;
        c.bay = bay;
        c.argv = split(args.str(key.c_str(), ""));
        if (c.argv.empty()) continue;
        kids.push_back(c);
    }

    for (Child& c : kids) {
        notifyIsolator(service, c.bay, true);
        c.pid = spawnChild(c.argv);
        std::printf("cs_supervisor: bay %d monitor started pid %d (%s)\n", c.bay, static_cast<int>(c.pid),
                    c.argv[0].c_str());
    }
    std::fflush(stdout);

    while (!g_stop) {
        int st = 0;
        pid_t pid = waitpid(-1, &st, WNOHANG);
        uint64_t now = monoMs();
        if (pid > 0) {
            for (Child& c : kids) {
                if (c.pid != pid) continue;
                c.pid = -1;
                c.exits.push_back(now);
                while (!c.exits.empty() && now - c.exits.front() > window) c.exits.pop_front();
                if (WIFSIGNALED(st)) {
                    std::printf("cs_supervisor: bay %d monitor killed by signal %d\n", c.bay, WTERMSIG(st));
                } else {
                    std::printf("cs_supervisor: bay %d monitor exited status %d\n", c.bay, WEXITSTATUS(st));
                }
                if (static_cast<long>(c.exits.size()) > max_restarts) {
                    c.given_up = true;
                    std::printf("cs_supervisor: bay %d monitor failed %zu times in %llu ms - NOT restarting; "
                                "bay stays disabled\n",
                                c.bay, c.exits.size(), static_cast<unsigned long long>(window));
                    notifyIsolator(service, c.bay, false);
                } else {
                    c.restart_at = now + backoff;
                }
            }
            std::fflush(stdout);
        }
        for (Child& c : kids) {
            if (c.pid == -1 && !c.given_up && c.restart_at && now >= c.restart_at) {
                c.restart_at = 0;
                c.pid = spawnChild(c.argv);
                if (c.pid == -1) {
                    c.exits.push_back(now);
                    c.restart_at = now + backoff;
                }
                std::printf("cs_supervisor: bay %d monitor restarted pid %d (trip stays latched until re-arm)\n",
                            c.bay, static_cast<int>(c.pid));
                std::fflush(stdout);
            }
        }
        sleepMs(100);
    }
    for (Child& c : kids)
        if (c.pid > 0) kill(c.pid, SIGTERM);
    for (Child& c : kids)
        if (c.pid > 0) waitpid(c.pid, nullptr, 0);
    return 0;
}
