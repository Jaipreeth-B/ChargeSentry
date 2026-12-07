// clock.hpp - monotonic time helpers (never use wall-clock time for timeouts).
#pragma once

#include <cerrno>
#include <cstdint>
#include <ctime>

namespace cs {

inline uint64_t monoMs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000u + static_cast<uint64_t>(ts.tv_nsec) / 1000000u;
}

inline uint64_t monoUs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000u + static_cast<uint64_t>(ts.tv_nsec) / 1000u;
}

inline void sleepMs(uint32_t ms) {
    timespec ts{};
    ts.tv_sec = ms / 1000u;
    ts.tv_nsec = static_cast<long>(ms % 1000u) * 1000000L;
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {
    }
}

}  // namespace cs
