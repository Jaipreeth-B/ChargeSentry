// UnoWatchdogCore.h - ChargeSentry independent cutoff logic.
//
// Header-only and free of Arduino/STL dependencies, so the SAME code runs:
//   * on the Arduino Uno (firmware/uno_watchdog/uno_watchdog.ino),
//   * in the host/QNX simulator (src/uno_sim),
//   * in the unit tests (tests/test_uno_core.cpp),
//   * and the frame helpers are used by the QNX isolator to build commands.
//
// Wire protocol (ASCII, 115200 8N1, NO flow control, one frame per line):
//   QNX -> Uno  command : C,<hb>,<r1>,<r2>*<CRC>\n
//   Uno -> QNX  ack     : A,<hb>,<r1>,<r2>,<mode>*<CRC>\n
//   Uno -> QNX  status  : S,<mode>,<r1>,<r2>,<trips>,<rejects>*<CRC>\n
//     hb   = heartbeat counter 0..65535, must CHANGE on every command
//     r1/r2= 1 permitted ON, 0 OFF   (what the Uno actually drives, in acks)
//     mode = B (boot, waiting for OFF/OFF), R (running), T (watchdog tripped)
//     CRC  = CRC-8 (poly 0x07, init 0x00) over the text before '*', 2 hex digits
#ifndef CHARGESENTRY_UNO_WATCHDOG_CORE_H
#define CHARGESENTRY_UNO_WATCHDOG_CORE_H

#include <stddef.h>
#include <stdint.h>

namespace cs {

inline uint8_t crc8(const char* data, size_t len) {
    uint8_t crc = 0;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint8_t>(data[i]);
        for (uint8_t b = 0; b < 8; ++b) {
            crc = (crc & 0x80) ? static_cast<uint8_t>((crc << 1) ^ 0x07)
                               : static_cast<uint8_t>(crc << 1);
        }
    }
    return crc;
}

inline char hexDigit(uint8_t v) { return static_cast<char>(v < 10 ? '0' + v : 'A' + (v - 10)); }

inline int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

// Appends "*CC\n" to the body already in buf (NUL terminated, length len).
// Returns the new length, or 0 if it does not fit.
inline size_t sealFrame(char* buf, size_t len, size_t cap) {
    if (len + 5 > cap) return 0;  // '*', 2 hex, '\n', NUL
    uint8_t c = crc8(buf, len);
    buf[len++] = '*';
    buf[len++] = hexDigit(static_cast<uint8_t>(c >> 4));
    buf[len++] = hexDigit(static_cast<uint8_t>(c & 0x0F));
    buf[len++] = '\n';
    buf[len] = '\0';
    return len;
}

// Checks "<body>*CC" (trailing CR/LF already stripped or not). On success
// returns the body length (index of '*'); returns -1 when malformed/bad CRC.
inline int checkFrame(const char* line, size_t len) {
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) --len;
    if (len < 4 || line[len - 3] != '*') return -1;
    int hi = hexValue(line[len - 2]);
    int lo = hexValue(line[len - 1]);
    if (hi < 0 || lo < 0) return -1;
    size_t body = len - 3;
    if (crc8(line, body) != static_cast<uint8_t>((hi << 4) | lo)) return -1;
    return static_cast<int>(body);
}

// Minimal unsigned field reader for comma separated bodies.
// Parses digits at line[*pos] up to ',' or end; advances *pos past the comma.
inline bool readUnsigned(const char* line, size_t end, size_t* pos, uint32_t maxValue,
                         uint32_t* out) {
    size_t p = *pos;
    uint64_t v = 0;  // 64-bit accumulator: at most 10 digits, cannot overflow
    size_t digits = 0;
    while (p < end && line[p] != ',') {
        char ch = line[p];
        if (ch < '0' || ch > '9') return false;
        if (++digits > 10) return false;
        v = v * 10u + static_cast<uint64_t>(ch - '0');
        if (v > maxValue) return false;
        ++p;
    }
    if (digits == 0) return false;
    if (p < end) ++p;  // skip ','
    *pos = p;
    *out = static_cast<uint32_t>(v);
    return true;
}

struct Command {
    uint16_t hb;
    bool relay1;
    bool relay2;
};

// Parses a full command frame "C,<hb>,<r1>,<r2>*CC".
inline bool parseCommand(const char* line, size_t len, Command* out) {
    int body = checkFrame(line, len);
    if (body < 3 || line[0] != 'C' || line[1] != ',') return false;
    size_t end = static_cast<size_t>(body);
    size_t pos = 2;
    uint32_t hb = 0, r1 = 0, r2 = 0;
    if (!readUnsigned(line, end, &pos, 65535u, &hb)) return false;
    if (!readUnsigned(line, end, &pos, 1u, &r1)) return false;
    if (!readUnsigned(line, end, &pos, 1u, &r2)) return false;
    if (pos != end) return false;
    out->hb = static_cast<uint16_t>(hb);
    out->relay1 = (r1 == 1);
    out->relay2 = (r2 == 1);
    return true;
}

enum Mode : uint8_t { MODE_BOOT = 'B', MODE_RUNNING = 'R', MODE_TRIPPED = 'T' };

enum CommandResult : uint8_t {
    CMD_ACCEPTED = 0,   // fresh command applied, timer refreshed
    CMD_DUPLICATE = 1,  // same heartbeat as last time: ignored, timer NOT refreshed
    CMD_BLOCKED = 2     // ON requested before an OFF/OFF handshake: outputs held OFF
};

// The Uno's independent authority.
//  * Only a valid command whose heartbeat differs from the previous one
//    refreshes the timer (a stuck sender repeating one frame cannot keep
//    the outputs alive).
//  * When the timer expires both outputs are released and mode becomes
//    TRIPPED. After boot or a trip, the controller must first send OFF/OFF
//    before any ON is honoured: a frozen-then-resumed controller cannot
//    silently re-energise a bay.
class WatchdogCore {
public:
    explicit WatchdogCore(uint32_t timeoutMs)
        : timeoutMs_(timeoutMs), lastGoodMs_(0), lastHb_(0), haveHb_(false),
          mode_(MODE_BOOT), relay1_(false), relay2_(false), trips_(0), rejects_(0) {}

    CommandResult onCommand(const Command& c, uint32_t nowMs) {
        if (haveHb_ && c.hb == lastHb_) {
            ++rejects_;
            return CMD_DUPLICATE;
        }
        haveHb_ = true;
        lastHb_ = c.hb;
        if (mode_ != MODE_RUNNING) {
            if (c.relay1 || c.relay2) {
                ++rejects_;
                relay1_ = relay2_ = false;
                return CMD_BLOCKED;
            }
            mode_ = MODE_RUNNING;  // OFF/OFF handshake received
        }
        relay1_ = c.relay1;
        relay2_ = c.relay2;
        lastGoodMs_ = nowMs;
        return CMD_ACCEPTED;
    }

    void onRejectedFrame() { ++rejects_; }

    // Call often (every loop). Returns true exactly when the watchdog trips.
    bool tick(uint32_t nowMs) {
        if (mode_ == MODE_RUNNING && static_cast<uint32_t>(nowMs - lastGoodMs_) >= timeoutMs_) {
            mode_ = MODE_TRIPPED;
            relay1_ = relay2_ = false;
            ++trips_;
            return true;
        }
        return false;
    }

    bool relay1() const { return relay1_; }
    bool relay2() const { return relay2_; }
    Mode mode() const { return mode_; }
    uint16_t lastHb() const { return lastHb_; }
    uint32_t trips() const { return trips_; }
    uint32_t rejects() const { return rejects_; }
    uint32_t timeoutMs() const { return timeoutMs_; }
    uint32_t msSinceGood(uint32_t nowMs) const { return static_cast<uint32_t>(nowMs - lastGoodMs_); }

private:
    uint32_t timeoutMs_;
    uint32_t lastGoodMs_;
    uint16_t lastHb_;
    bool haveHb_;
    Mode mode_;
    bool relay1_;
    bool relay2_;
    uint32_t trips_;
    uint32_t rejects_;
};

// ---- small formatting helpers (no printf needed on the AVR) ----

inline size_t appendChar(char* buf, size_t len, size_t cap, char c) {
    if (len + 1 < cap) {
        buf[len++] = c;
        buf[len] = '\0';
    }
    return len;
}

inline size_t appendUnsigned(char* buf, size_t len, size_t cap, uint32_t v) {
    char tmp[11];
    size_t n = 0;
    do {
        tmp[n++] = static_cast<char>('0' + (v % 10u));
        v /= 10u;
    } while (v != 0 && n < sizeof(tmp));
    while (n > 0) len = appendChar(buf, len, cap, tmp[--n]);
    return len;
}

// "C,<hb>,<r1>,<r2>*CC\n"
inline size_t formatCommand(char* buf, size_t cap, uint16_t hb, bool r1, bool r2) {
    size_t n = 0;
    if (cap == 0) return 0;
    buf[0] = '\0';
    n = appendChar(buf, n, cap, 'C');
    n = appendChar(buf, n, cap, ',');
    n = appendUnsigned(buf, n, cap, hb);
    n = appendChar(buf, n, cap, ',');
    n = appendChar(buf, n, cap, r1 ? '1' : '0');
    n = appendChar(buf, n, cap, ',');
    n = appendChar(buf, n, cap, r2 ? '1' : '0');
    return sealFrame(buf, n, cap);
}

// "A,<hb>,<r1>,<r2>,<mode>*CC\n"
inline size_t formatAck(char* buf, size_t cap, uint16_t hb, bool r1, bool r2, Mode m) {
    size_t n = 0;
    if (cap == 0) return 0;
    buf[0] = '\0';
    n = appendChar(buf, n, cap, 'A');
    n = appendChar(buf, n, cap, ',');
    n = appendUnsigned(buf, n, cap, hb);
    n = appendChar(buf, n, cap, ',');
    n = appendChar(buf, n, cap, r1 ? '1' : '0');
    n = appendChar(buf, n, cap, ',');
    n = appendChar(buf, n, cap, r2 ? '1' : '0');
    n = appendChar(buf, n, cap, ',');
    n = appendChar(buf, n, cap, static_cast<char>(m));
    return sealFrame(buf, n, cap);
}

// "S,<mode>,<r1>,<r2>,<trips>,<rejects>*CC\n"
inline size_t formatStatus(char* buf, size_t cap, const WatchdogCore& w) {
    size_t n = 0;
    if (cap == 0) return 0;
    buf[0] = '\0';
    n = appendChar(buf, n, cap, 'S');
    n = appendChar(buf, n, cap, ',');
    n = appendChar(buf, n, cap, static_cast<char>(w.mode()));
    n = appendChar(buf, n, cap, ',');
    n = appendChar(buf, n, cap, w.relay1() ? '1' : '0');
    n = appendChar(buf, n, cap, ',');
    n = appendChar(buf, n, cap, w.relay2() ? '1' : '0');
    n = appendChar(buf, n, cap, ',');
    n = appendUnsigned(buf, n, cap, w.trips());
    n = appendChar(buf, n, cap, ',');
    n = appendUnsigned(buf, n, cap, w.rejects());
    return sealFrame(buf, n, cap);
}

struct UnoReport {
    char kind;  // 'A' or 'S'
    uint16_t hb;  // ack only
    bool relay1;
    bool relay2;
    char mode;
    uint32_t trips;    // status only
    uint32_t rejects;  // status only
};

// Parses an ack or status line coming back from the Uno.
inline bool parseUnoReport(const char* line, size_t len, UnoReport* out) {
    int body = checkFrame(line, len);
    if (body < 3 || line[1] != ',') return false;
    size_t end = static_cast<size_t>(body);
    size_t pos = 2;
    uint32_t v = 0, r1 = 0, r2 = 0;
    out->kind = line[0];
    out->hb = 0;
    out->trips = out->rejects = 0;
    if (line[0] == 'A') {
        if (!readUnsigned(line, end, &pos, 65535u, &v)) return false;
        out->hb = static_cast<uint16_t>(v);
        if (!readUnsigned(line, end, &pos, 1u, &r1)) return false;
        if (!readUnsigned(line, end, &pos, 1u, &r2)) return false;
        if (pos + 1 != end) return false;
        out->mode = line[pos];
    } else if (line[0] == 'S') {
        if (pos + 2 > end || line[pos + 1] != ',') return false;
        out->mode = line[pos];
        pos += 2;
        if (!readUnsigned(line, end, &pos, 1u, &r1)) return false;
        if (!readUnsigned(line, end, &pos, 1u, &r2)) return false;
        if (!readUnsigned(line, end, &pos, 0xFFFFFFFFu, &out->trips)) return false;
        if (!readUnsigned(line, end, &pos, 0xFFFFFFFFu, &out->rejects)) return false;
        if (pos != end) return false;
    } else {
        return false;
    }
    if (out->mode != MODE_BOOT && out->mode != MODE_RUNNING && out->mode != MODE_TRIPPED) return false;
    out->relay1 = (r1 == 1);
    out->relay2 = (r2 == 1);
    return true;
}

}  // namespace cs

#endif  // CHARGESENTRY_UNO_WATCHDOG_CORE_H
