// event_log.hpp - non-blocking event logger.
//
// The decision loop only copies a short record into a bounded ring buffer
// (a few microseconds under a priority-inheriting mutex) and never touches
// the console or file system. A low-priority thread does the slow I/O.
// When the buffer is full the record is dropped and counted: relay
// decisions are never held up by logging.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace cs {

class EventLog {
public:
    EventLog() = default;
    ~EventLog();

    // csv_path may be empty (console only).
    bool start(const std::string& csv_path, int thread_priority, bool echo_console, std::string& err);
    void stop();

    // printf-style human line, also written to the CSV "detail" column.
    // Fields: bay (0 = system), event, reason, source, temp text, stale_ms,
    // elapsed_ms. Pass "" for unused text fields and -1 for unused numbers.
    void record(uint64_t t_ms, int bay, const char* event, const char* reason, const char* source,
                const char* temp, long stale_ms, long elapsed_ms, const char* fmt, ...)
#if defined(__GNUC__)
        __attribute__((format(printf, 10, 11)))
#endif
        ;

    uint32_t dropped() const { return dropped_; }

private:
    void run();

    static constexpr std::size_t kCapacity = 512;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::string> queue_;
    std::thread thread_;
    bool running_ = false;
    bool echo_ = true;
    FILE* csv_ = nullptr;
    uint32_t dropped_ = 0;
};

}  // namespace cs
