// cs_fake_esp32 - stands in for the ESP32 + DHT11 node: sends the same UDP
// frames to cs_bay1_net. Useful on the VirtualBox target and in tests.
//
//   cs_fake_esp32 [--host 127.0.0.1] [--port 5005] [--period-ms 2000]
//                 [--temp-c 26.0] [--dup-every N] [--invalid-every N]
//   SIGUSR1 toggles a +30 C "hot" offset.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <cstring>

#include "chargesentry/args.hpp"
#include "chargesentry/clock.hpp"
#include "chargesentry/sensor_frame.hpp"

using namespace cs;

namespace {
volatile sig_atomic_t g_stop = 0;
volatile sig_atomic_t g_hot = 0;
void onStop(int) { g_stop = 1; }
void onUsr1(int) { g_hot = !g_hot; }
}  // namespace

int main(int argc, char** argv) {
    Args args(argc, argv);
    const std::string host = args.str("host", "127.0.0.1");
    const int port = static_cast<int>(args.num("port", 5005));
    const uint32_t period = static_cast<uint32_t>(args.num("period-ms", 2000));
    const double temp = args.real("temp-c", 26.0);
    const long dup_every = args.num("dup-every", 0);
    const long invalid_every = args.num("invalid-every", 0);
    const bool quiet = args.has("quiet");

    struct sigaction sa {};
    sigemptyset(&sa.sa_mask);
    sa.sa_handler = onStop;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    sa.sa_handler = onUsr1;
    sigaction(SIGUSR1, &sa, nullptr);

    int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(static_cast<uint16_t>(port));
    if (inet_pton(AF_INET, host.c_str(), &to.sin_addr) != 1) {
        std::fprintf(stderr, "bad --host\n");
        return 2;
    }
    SensorFrame f;
    f.bay = 1;
    f.session = static_cast<uint32_t>(monoUs()) ^ (static_cast<uint32_t>(::getpid()) << 16);
    while (!g_stop) {
        double t = temp + 0.4 * std::sin(f.seq / 5.0) + (g_hot ? 30.0 : 0.0);
        f.temp_c_x10 = static_cast<int32_t>(std::lround(t * 10.0));
        f.valid = !(invalid_every > 0 && f.seq > 0 && f.seq % static_cast<uint32_t>(invalid_every) == 0);
        if (!f.valid) f.temp_c_x10 = 0;
        char buf[96];
        std::size_t n = formatSensorFrame(buf, sizeof(buf), f);
        ::sendto(fd, buf, n, 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
        if (dup_every > 0 && f.seq % static_cast<uint32_t>(dup_every) == 0)
            ::sendto(fd, buf, n, 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));  // duplicate on purpose
        if (!quiet) {
            std::printf("fake_esp32: %s", buf);
            std::fflush(stdout);
        }
        ++f.seq;
        sleepMs(period);
    }
    ::close(fd);
    return 0;
}
