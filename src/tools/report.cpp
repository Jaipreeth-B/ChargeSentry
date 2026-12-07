// cs_report - summarise trial timings from the isolator's CSV event log.
//
//   cs_report chargesentry_events.csv
//
// For every TRIP reason: trial count and min/mean/max of
//   * elapsed_ms   - last valid sample -> software trip decision
//   * decision lag - elapsed_ms minus the stale window (STALE_DATA only),
//                    i.e. how late the periodic check noticed
// and for UNO_ACK rows the command -> Uno-applied round trip.
// Physical cutoff time (LED actually dark) must be measured separately with
// a timing instrument or timestamped video, as the build guide requires.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {
struct Stat {
    long n = 0;
    double sum = 0, mn = 0, mx = 0;
    void add(double v) {
        if (n == 0 || v < mn) mn = v;
        if (n == 0 || v > mx) mx = v;
        sum += v;
        ++n;
    }
    void print(const char* label) const {
        if (n == 0) return;
        std::printf("  %-34s n=%-4ld min=%-8.1f mean=%-8.1f max=%-8.1f\n", label, n, mn, sum / n, mx);
    }
};

std::vector<std::string> splitCsv(const std::string& line) {
    std::vector<std::string> f;
    std::string cur;
    for (char c : line) {
        if (c == ',') {
            f.push_back(cur);
            cur.clear();
        } else if (c != '\n' && c != '\r') {
            cur += c;
        }
    }
    f.push_back(cur);
    return f;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: cs_report <events.csv>\n");
        return 2;
    }
    FILE* fp = std::fopen(argv[1], "r");
    if (!fp) {
        std::perror(argv[1]);
        return 1;
    }
    std::map<std::string, Stat> elapsed, lag;
    Stat ack;
    char buf[512];
    long rows = 0;
    while (std::fgets(buf, sizeof(buf), fp)) {
        auto f = splitCsv(buf);
        if (f.size() < 9 || f[0] == "t_ms") continue;
        ++rows;
        const std::string& ev = f[2];
        const std::string& reason = f[3];
        if (ev == "TRIP" && !f[7].empty() && f[8].find("already off") == std::string::npos) {
            std::string key = "bay" + f[1] + " " + reason + (f[4] == "SIMULATED" ? " (simulated)" : "");
            double e = std::atof(f[7].c_str());
            elapsed[key].add(e);
            if (reason == "STALE_DATA" && !f[6].empty()) lag[key].add(e - std::atof(f[6].c_str()));
        } else if (ev == "UNO_ACK" && !f[7].empty()) {
            ack.add(std::atof(f[7].c_str()));
        }
    }
    std::fclose(fp);
    std::printf("ChargeSentry timing summary (%ld log rows)\n", rows);
    std::printf("Last valid sample -> software trip decision (ms):\n");
    for (auto& kv : elapsed) kv.second.print(kv.first.c_str());
    if (!lag.empty()) {
        std::printf("Stale detection lag beyond the stale window (ms):\n");
        for (auto& kv : lag) kv.second.print(kv.first.c_str());
    }
    std::printf("Output-change command -> Uno acknowledged (ms):\n");
    ack.print("UNO_ACK round trip");
    std::printf("Physical cutoff (LED dark) is NOT in this log: measure with video/instrument.\n");
    return 0;
}
