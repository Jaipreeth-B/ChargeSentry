// sched.hpp - thread priority helper.
//
// QNX: priorities 1..255, default 10. The isolator's decision thread runs
// above logging/dashboard work (e.g. 30 vs 10). Unprivileged processes may
// be limited (procnto -P); failure is reported, not fatal.
#pragma once

#include <pthread.h>
#include <sched.h>

#include <cerrno>
#include <cstring>
#include <string>

namespace cs {

inline bool setCurrentThreadPriority(int prio, std::string* err) {
    if (prio <= 0) return true;
    sched_param sp{};
    sp.sched_priority = prio;
#if defined(__QNX__)
    int policy = SCHED_RR;
#else
    int policy = SCHED_FIFO;  // needs CAP_SYS_NICE on Linux; harmless if refused
#endif
    int rc = pthread_setschedparam(pthread_self(), policy, &sp);
    if (rc != 0) {
        if (err) *err = std::string("pthread_setschedparam(") + std::to_string(prio) + "): " + std::strerror(rc);
        return false;
    }
    return true;
}

}  // namespace cs
