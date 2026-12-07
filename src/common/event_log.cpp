#include "chargesentry/event_log.hpp"

#include <cerrno>
#include <cstdarg>
#include <cstring>

#include "chargesentry/sched.hpp"

namespace cs {

EventLog::~EventLog() { stop(); }

bool EventLog::start(const std::string& csv_path, int thread_priority, bool echo_console, std::string& err) {
    echo_ = echo_console;
    if (!csv_path.empty()) {
        csv_ = std::fopen(csv_path.c_str(), "a");
        if (!csv_) {
            err = "cannot open log file " + csv_path + ": " + std::strerror(errno);
            return false;
        }
        std::fseek(csv_, 0, SEEK_END);
        if (std::ftell(csv_) == 0) {
            std::fputs("t_ms,bay,event,reason,source,temp_c,stale_ms,elapsed_ms,detail\n", csv_);
            std::fflush(csv_);
        }
    }
    running_ = true;
    thread_ = std::thread([this, thread_priority] {
        setCurrentThreadPriority(thread_priority, nullptr);
        run();
    });
    return true;
}

void EventLog::stop() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!running_) return;
        running_ = false;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    if (csv_) {
        std::fclose(csv_);
        csv_ = nullptr;
    }
}

void EventLog::record(uint64_t t_ms, int bay, const char* event, const char* reason, const char* source,
                      const char* temp, long stale_ms, long elapsed_ms, const char* fmt, ...) {
    char detail[160];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(detail, sizeof(detail), fmt, ap);
    va_end(ap);
    for (char* p = detail; *p; ++p) {
        if (*p == ',' || *p == '\n') *p = ';';  // keep CSV columns intact
    }
    char stale[24] = "", elapsed[24] = "";
    if (stale_ms >= 0) std::snprintf(stale, sizeof(stale), "%ld", stale_ms);
    if (elapsed_ms >= 0) std::snprintf(elapsed, sizeof(elapsed), "%ld", elapsed_ms);
    char line[320];
    std::snprintf(line, sizeof(line), "%llu,%d,%s,%s,%s,%s,%s,%s,%s", static_cast<unsigned long long>(t_ms), bay,
                  event, reason, source, temp, stale, elapsed, detail);
    std::unique_lock<std::mutex> lk(mu_);
    if (queue_.size() >= kCapacity) {
        ++dropped_;
        return;
    }
    queue_.emplace_back(line);
    lk.unlock();
    cv_.notify_one();
}

void EventLog::run() {
    std::unique_lock<std::mutex> lk(mu_);
    for (;;) {
        cv_.wait(lk, [this] { return !queue_.empty() || !running_; });
        if (queue_.empty() && !running_) break;
        std::deque<std::string> batch;
        batch.swap(queue_);
        lk.unlock();
        for (const std::string& l : batch) {
            if (csv_) std::fprintf(csv_, "%s\n", l.c_str());
            if (echo_) {
                // Human-friendly console form: "[t_ms] bay=N EVENT reason ... detail"
                std::printf("[cs] %s\n", l.c_str());
            }
        }
        if (csv_) std::fflush(csv_);
        if (echo_) std::fflush(stdout);
        lk.lock();
    }
}

}  // namespace cs
