// sensor_frame.hpp - parse/format the ESP32 UDP datagram
//     CS1,<bay>,<session hex>,<seq>,<temp_c_x10>,<valid>*<CRC>
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "UnoWatchdogCore.h"

namespace cs {

struct SensorFrame {
    uint32_t bay = 0;
    uint32_t session = 0;
    uint32_t seq = 0;
    int32_t temp_c_x10 = 0;
    bool valid = false;
};

inline bool parseSensorFrame(const char* data, std::size_t len, SensorFrame* out) {
    char line[96];
    if (len == 0 || len >= sizeof(line)) return false;
    std::memcpy(line, data, len);
    line[len] = '\0';
    int body = checkFrame(line, len);
    if (body < 5 || std::strncmp(line, "CS1,", 4) != 0) return false;
    line[body] = '\0';
    char* fields[7] = {};
    int n = 0;
    char* save = nullptr;
    for (char* tok = strtok_r(line, ",", &save); tok && n < 7; tok = strtok_r(nullptr, ",", &save)) fields[n++] = tok;
    if (n != 6) return false;  // exactly six fields
    char* end = nullptr;
    unsigned long bay = std::strtoul(fields[1], &end, 10);
    if (*end) return false;
    unsigned long session = std::strtoul(fields[2], &end, 16);
    if (*end) return false;
    unsigned long seq = std::strtoul(fields[3], &end, 10);
    if (*end) return false;
    long temp = std::strtol(fields[4], &end, 10);
    if (*end || temp < -2000 || temp > 2000) return false;
    if (std::strcmp(fields[5], "0") != 0 && std::strcmp(fields[5], "1") != 0) return false;
    out->bay = static_cast<uint32_t>(bay);
    out->session = static_cast<uint32_t>(session);
    out->seq = static_cast<uint32_t>(seq);
    out->temp_c_x10 = static_cast<int32_t>(temp);
    out->valid = fields[5][0] == '1';
    return true;
}

inline std::size_t formatSensorFrame(char* buf, std::size_t cap, const SensorFrame& f) {
    int n = std::snprintf(buf, cap, "CS1,%u,%08X,%u,%d,%d", f.bay, f.session, f.seq, f.temp_c_x10, f.valid ? 1 : 0);
    if (n <= 0 || static_cast<std::size_t>(n) >= cap) return 0;
    return sealFrame(buf, static_cast<std::size_t>(n), cap);
}

}  // namespace cs
