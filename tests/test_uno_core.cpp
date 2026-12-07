#include <cstring>

#include "UnoWatchdogCore.h"
#include "check.hpp"

using namespace cs;

namespace {
Command C(uint16_t hb, bool r1, bool r2) { return Command{hb, r1, r2}; }
}

TEST(boot_requires_off_handshake) {
    WatchdogCore w(1000);
    CHECK(w.mode() == MODE_BOOT);
    CHECK(w.onCommand(C(1, true, true), 0) == CMD_BLOCKED);
    CHECK(!w.relay1() && !w.relay2());
    CHECK(w.onCommand(C(2, false, false), 10) == CMD_ACCEPTED);
    CHECK(w.mode() == MODE_RUNNING);
    CHECK(w.onCommand(C(3, true, false), 20) == CMD_ACCEPTED);
    CHECK(w.relay1() && !w.relay2());
}

TEST(timeout_releases_both_relays) {
    WatchdogCore w(1000);
    w.onCommand(C(1, false, false), 0);
    w.onCommand(C(2, true, true), 100);
    CHECK(!w.tick(1099));
    CHECK(w.relay1() && w.relay2());
    CHECK(w.tick(1100));
    CHECK(!w.relay1() && !w.relay2());
    CHECK(w.mode() == MODE_TRIPPED);
    CHECK(w.trips() == 1);
}

TEST(repeated_heartbeat_does_not_refresh) {
    WatchdogCore w(1000);
    w.onCommand(C(1, false, false), 0);
    w.onCommand(C(2, true, true), 0);
    for (uint32_t t = 100; t < 1000; t += 100) CHECK(w.onCommand(C(2, true, true), t) == CMD_DUPLICATE);
    CHECK(w.tick(1000));
}

TEST(after_trip_on_is_blocked_until_off) {
    WatchdogCore w(500);
    w.onCommand(C(1, false, false), 0);
    w.onCommand(C(2, true, true), 0);
    w.tick(600);
    CHECK(w.onCommand(C(3, true, true), 700) == CMD_BLOCKED);  // frozen controller resumes
    CHECK(!w.relay1());
    CHECK(w.mode() == MODE_TRIPPED);
    CHECK(w.onCommand(C(4, false, false), 800) == CMD_ACCEPTED);
    CHECK(w.mode() == MODE_RUNNING);
    CHECK(w.onCommand(C(5, false, true), 900) == CMD_ACCEPTED);
    CHECK(w.relay2());
}

TEST(millis_wraparound) {
    WatchdogCore w(1000);
    uint32_t t0 = 0xFFFFFF00u;
    w.onCommand(C(1, false, false), t0);
    w.onCommand(C(2, true, false), t0);
    CHECK(!w.tick(t0 + 999));  // wraps past zero
    CHECK(w.tick(t0 + 1000));
}

TEST(frame_roundtrip_and_crc) {
    char buf[32];
    std::size_t n = formatCommand(buf, sizeof(buf), 12345, true, false);
    CHECK(n > 0 && buf[n - 1] == '\n');
    Command c{};
    CHECK(parseCommand(buf, n, &c));
    CHECK(c.hb == 12345 && c.relay1 && !c.relay2);
    buf[2] = '9';  // corrupt one digit
    CHECK(!parseCommand(buf, n, &c));
    CHECK(!parseCommand("C,1,1,1*00", 10, &c));
    CHECK(!parseCommand("C,70000,1,1", 11, &c));
    char bad[32];
    std::strcpy(bad, "C,1,2,0");
    std::size_t k = sealFrame(bad, std::strlen(bad), sizeof(bad));
    CHECK(!parseCommand(bad, k, &c));  // relay value 2 rejected
}

TEST(ack_and_status_parse) {
    char buf[48];
    std::size_t n = formatAck(buf, sizeof(buf), 7, true, false, MODE_RUNNING);
    UnoReport r{};
    CHECK(parseUnoReport(buf, n, &r));
    CHECK(r.kind == 'A' && r.hb == 7 && r.relay1 && !r.relay2 && r.mode == 'R');
    WatchdogCore w(1000);
    n = formatStatus(buf, sizeof(buf), w);
    CHECK(parseUnoReport(buf, n, &r));
    CHECK(r.kind == 'S' && r.mode == 'B' && !r.relay1 && r.trips == 0);
}

int main() {
    RUN(boot_requires_off_handshake);
    RUN(timeout_releases_both_relays);
    RUN(repeated_heartbeat_does_not_refresh);
    RUN(after_trip_on_is_blocked_until_off);
    RUN(millis_wraparound);
    RUN(frame_roundtrip_and_crc);
    RUN(ack_and_status_parse);
    return finish();
}
