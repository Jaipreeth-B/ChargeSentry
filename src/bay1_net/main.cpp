// cs_bay1_net - Bay 1 monitor (physical input).
//
// Listens for the ESP32's UDP datagrams, checks framing/CRC/bay id, and
// forwards each sample to cs_isolator by QNX message passing. Freshness,
// duplicate and session handling are decided by the isolator (single source
// of truth); this process only filters garbage.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

#include "chargesentry/args.hpp"
#include "chargesentry/clock.hpp"
#include "chargesentry/monitor_client.hpp"
#include "chargesentry/sensor_frame.hpp"

using namespace cs;

namespace {
volatile sig_atomic_t g_stop = 0;
void onSignal(int) { g_stop = 1; }
}  // namespace

int main(int argc, char** argv) {
    Args args(argc, argv);
    if (args.has("help")) {
        std::printf(
            "cs_bay1_net [--port 5005] [--bay 1] [--allow 192.168.1.60] [--name chargesentry] [--quiet]\n");
        return 0;
    }
    const int port = static_cast<int>(args.num("port", 5005));
    const uint32_t bay = static_cast<uint32_t>(args.num("bay", 1));
    const std::string allow = args.str("allow", "");
    const bool quiet = args.has("quiet");
    MonitorClient iso(args.str("name", proto::kServiceName));

    struct sigaction sa {};
    sa.sa_handler = onSignal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);

    int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        std::perror("socket");
        return 1;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        std::fprintf(stderr, "bind UDP %d: %s\n", port, std::strerror(errno));
        return 1;
    }
    in_addr allow_addr{};
    if (!allow.empty() && inet_pton(AF_INET, allow.c_str(), &allow_addr) != 1) {
        std::fprintf(stderr, "bad --allow address\n");
        return 2;
    }
    std::printf("cs_bay1_net: bay %u listening on UDP %d (physical DHT11 via ESP32)\n", bay, port);
    std::fflush(stdout);

    unsigned long rx = 0, bad = 0, fwd = 0;
    uint64_t last_report = monoMs();
    while (!g_stop) {
        pollfd p{fd, POLLIN, 0};
        int r = ::poll(&p, 1, 500);
        uint64_t now = monoMs();
        if (now - last_report >= 10000) {
            std::printf("cs_bay1_net: rx=%lu forwarded=%lu rejected=%lu\n", rx, fwd, bad);
            std::fflush(stdout);
            last_report = now;
        }
        if (r <= 0) continue;
        char buf[128];
        sockaddr_in from{};
        socklen_t flen = sizeof(from);
        ssize_t n = ::recvfrom(fd, buf, sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &flen);
        if (n <= 0) continue;
        ++rx;
        if (!allow.empty() && from.sin_addr.s_addr != allow_addr.s_addr) {
            ++bad;
            continue;
        }
        SensorFrame f;
        if (!parseSensorFrame(buf, static_cast<std::size_t>(n), &f) || f.bay != bay) {
            ++bad;
            if (!quiet) std::fprintf(stderr, "cs_bay1_net: rejected malformed datagram (%zd bytes)\n", n);
            continue;
        }
        if (iso.send(makeSample(static_cast<uint8_t>(bay), proto::Source::Physical, f.session, f.seq, f.temp_c_x10,
                                f.valid))) {
            ++fwd;
        }
        if (!quiet) {
            char t[16];
            std::printf("bay%u physical seq=%u temp=%s valid=%d\n", bay, f.seq, fmtTemp(t, sizeof(t), f.temp_c_x10),
                        f.valid);
            std::fflush(stdout);
        }
    }
    ::close(fd);
    return 0;
}
