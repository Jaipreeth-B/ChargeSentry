// monitor_client.hpp - shared helper for bay monitors: forwards samples to
// the isolator and reconnects transparently if the isolator restarts.
#pragma once

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>

#include "chargesentry/clock.hpp"
#include "chargesentry/ipc.hpp"
#include "chargesentry/protocol.hpp"

namespace cs {

class MonitorClient {
public:
    explicit MonitorClient(std::string service, uint32_t timeout_ms = 250)
        : service_(std::move(service)), timeout_ms_(timeout_ms) {}

    // Returns true if the isolator acknowledged the sample.
    bool send(const proto::SampleMsg& m) {
        uint64_t now = monoMs();
        if (!client_.connected()) {
            if (now < next_connect_ms_) return false;
            std::string err;
            if (!client_.connect(service_.c_str(), err)) {
                if (!warned_) {
                    std::fprintf(stderr, "monitor: %s (will keep retrying)\n", err.c_str());
                    warned_ = true;
                }
                next_connect_ms_ = now + 500;
                return false;
            }
            std::fprintf(stderr, "monitor: connected to isolator '%s'\n", service_.c_str());
            warned_ = false;
        }
        proto::Reply rep{};
        int rc = client_.send(&m, sizeof(m), &rep, sizeof(rep), timeout_ms_);
        if (rc != 0) {
            std::fprintf(stderr, "monitor: send failed: %s (reconnecting)\n", std::strerror(rc));
            client_.close();
            next_connect_ms_ = now + 200;
            return false;
        }
        return true;
    }

private:
    std::string service_;
    uint32_t timeout_ms_;
    ipc::Client client_;
    uint64_t next_connect_ms_ = 0;
    bool warned_ = false;
};

inline proto::SampleMsg makeSample(uint8_t bay, proto::Source src, uint32_t session, uint32_t seq, int32_t tx10,
                                   bool valid) {
    proto::SampleMsg m{};
    m.hdr.type = proto::kMsgSample;
    m.hdr.version = proto::kVersion;
    m.bay = bay;
    m.source = static_cast<uint8_t>(src);
    m.valid = valid ? 1 : 0;
    m.session = session;
    m.seq = seq;
    m.temp_c_x10 = tx10;
    return m;
}

}  // namespace cs
