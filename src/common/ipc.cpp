#include "chargesentry/ipc.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <vector>

#include "chargesentry/clock.hpp"

#if CS_IPC_QNX
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include <sys/siginfo.h>
#include <time.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

namespace cs::ipc {

#if CS_IPC_QNX
// =====================================================================
//                      QNX native message passing
// =====================================================================
namespace {
constexpr int kTickPulseCode = _PULSE_CODE_MINAVAIL + 1;
}

Server::~Server() { close(); }

bool Server::open(const char* name, uint32_t tick_ms, std::string& err) {
    tick_ms_ = tick_ms ? tick_ms : 100;
    // Registers /dev/name/local/<name>; clients find us with name_open().
    name_attach_t* att = name_attach(nullptr, name, 0);
    if (!att) {
        err = std::string("name_attach failed: ") + strerror(errno) +
              " (is another isolator already running?)";
        return false;
    }
    attach_ = att;
    chid_ = att->chid;

    // Periodic timer -> pulse on our own channel. The isolator therefore
    // wakes up and checks freshness even if every bay process has died.
    timer_coid_ = ConnectAttach(0, 0, chid_, _NTO_SIDE_CHANNEL, 0);
    if (timer_coid_ == -1) {
        err = std::string("ConnectAttach failed: ") + strerror(errno);
        return false;
    }
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, timer_coid_, SIGEV_PULSE_PRIO_INHERIT, kTickPulseCode, 0);
    // Do not use alarm(): QNX SDP 8.0 known issue 2951223.
    if (timer_create(CLOCK_MONOTONIC, &ev, &timer_id_) == -1) {
        err = std::string("timer_create failed: ") + strerror(errno);
        return false;
    }
    timer_valid_ = true;
    struct itimerspec it {};
    it.it_value.tv_sec = tick_ms_ / 1000;
    it.it_value.tv_nsec = static_cast<long>(tick_ms_ % 1000) * 1000000L;
    it.it_interval = it.it_value;
    if (timer_settime(timer_id_, 0, &it, nullptr) == -1) {
        err = std::string("timer_settime failed: ") + strerror(errno);
        return false;
    }
    return true;
}

Incoming Server::wait() {
    for (;;) {
        struct _msg_info info;
        int rcvid = MsgReceive(chid_, buf_, sizeof(buf_), &info);
        if (rcvid == -1) {
            Incoming in;
            in.err = errno;
            in.kind = (errno == EINTR) ? Incoming::Interrupted : Incoming::Error;
            return in;
        }
        if (rcvid == 0) {  // pulse
            const struct _pulse* p = reinterpret_cast<const struct _pulse*>(buf_);
            if (p->code == kTickPulseCode) {
                Incoming in;
                in.kind = Incoming::Tick;
                return in;
            }
            if (p->code == _PULSE_CODE_DISCONNECT) {
                // A client went away (name_close or process death).
                ConnectDetach(p->scoid);
            }
            continue;  // _PULSE_CODE_UNBLOCK etc.: we always reply immediately
        }
        uint16_t type = 0;
        std::memcpy(&type, buf_, sizeof(type));
        if (type == _IO_CONNECT) {  // sent by name_open()
            MsgReply(rcvid, EOK, nullptr, 0);
            continue;
        }
        if (type > _IO_BASE && type <= _IO_MAX) {
            MsgError(rcvid, ENOSYS);
            continue;
        }
        Incoming in;
        in.kind = Incoming::Message;
        in.handle.rcvid = rcvid;
        in.data = buf_;
        in.len = std::min<std::size_t>(info.msglen, sizeof(buf_));
        return in;
    }
}

void Server::reply(const ReplyHandle& h, const void* data, std::size_t len) {
    MsgReply(h.rcvid, EOK, data, len);
}

void Server::replyError(const ReplyHandle& h, int error) { MsgError(h.rcvid, error); }

void Server::close() {
    if (timer_valid_) {
        timer_delete(timer_id_);
        timer_valid_ = false;
    }
    if (timer_coid_ != -1) {
        ConnectDetach(timer_coid_);
        timer_coid_ = -1;
    }
    if (attach_) {
        name_detach(static_cast<name_attach_t*>(attach_), 0);
        attach_ = nullptr;
        chid_ = -1;
    }
}

Client::~Client() { close(); }

bool Client::connect(const char* name, std::string& err) {
    close();
    coid_ = name_open(name, 0);
    if (coid_ == -1) {
        err = std::string("name_open(") + name + ") failed: " + strerror(errno) +
              " (is cs_isolator running?)";
        return false;
    }
    return true;
}

bool Client::connected() const { return coid_ != -1; }

int Client::send(const void* msg, std::size_t len, void* reply, std::size_t reply_cap, uint32_t timeout_ms,
                 std::size_t* reply_len) {
    if (coid_ == -1) return ENOTCONN;
    if (timeout_ms) {
        // Bound the whole SEND+REPLY blocked time so a wedged isolator can
        // never wedge a bay monitor.
        uint64_t ns = static_cast<uint64_t>(timeout_ms) * 1000000ull;
        TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, nullptr, &ns, nullptr);
    }
    long r = MsgSend(coid_, msg, len, reply, reply_cap);
    if (r == -1) return errno;
    if (reply_len) *reply_len = reply_cap;
    return 0;
}

void Client::close() {
    if (coid_ != -1) {
        name_close(coid_);
        coid_ = -1;
    }
}

#else
// =====================================================================
//         POSIX emulation (Unix datagram sockets) for dev hosts
// =====================================================================
namespace {
std::string socketPath(const char* name) { return std::string("/tmp/") + name + ".sock"; }

bool fillAddr(sockaddr_un& a, socklen_t& len, const std::string& path) {
    // Zero-initialise (cf. QNX known issue 3014662 on sun_path termination).
    std::memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    if (path.size() >= sizeof(a.sun_path)) return false;
    std::memcpy(a.sun_path, path.c_str(), path.size());
    len = static_cast<socklen_t>(sizeof(a));
    return true;
}
}  // namespace

Server::~Server() { close(); }

bool Server::open(const char* name, uint32_t tick_ms, std::string& err) {
    tick_ms_ = tick_ms ? tick_ms : 100;
    path_ = socketPath(name);
    fd_ = ::socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd_ < 0) {
        err = std::string("socket: ") + strerror(errno);
        return false;
    }
    sockaddr_un a;
    socklen_t alen;
    if (!fillAddr(a, alen, path_)) {
        err = "socket path too long";
        return false;
    }
    ::unlink(path_.c_str());
    if (::bind(fd_, reinterpret_cast<sockaddr*>(&a), alen) != 0) {
        err = std::string("bind ") + path_ + ": " + strerror(errno);
        return false;
    }
    next_tick_ms_ = monoMs() + tick_ms_;
    return true;
}

Incoming Server::wait() {
    for (;;) {
        uint64_t now = monoMs();
        if (now >= next_tick_ms_) {
            next_tick_ms_ += tick_ms_;
            if (next_tick_ms_ <= now) next_tick_ms_ = now + tick_ms_;
            Incoming in;
            in.kind = Incoming::Tick;
            return in;
        }
        pollfd p{fd_, POLLIN, 0};
        int r = ::poll(&p, 1, static_cast<int>(next_tick_ms_ - now));
        if (r < 0) {
            Incoming in;
            in.err = errno;
            in.kind = (errno == EINTR) ? Incoming::Interrupted : Incoming::Error;
            return in;
        }
        if (r == 0) continue;
        Incoming in;
        in.handle.addr_len = sizeof(in.handle.addr);
        ssize_t n = ::recvfrom(fd_, buf_, sizeof(buf_), 0, reinterpret_cast<sockaddr*>(&in.handle.addr),
                               &in.handle.addr_len);
        if (n < 0) {
            if (errno == EINTR) {
                in.kind = Incoming::Interrupted;
                return in;
            }
            continue;
        }
        in.kind = Incoming::Message;
        in.data = buf_;
        in.len = static_cast<std::size_t>(n);
        return in;
    }
}

void Server::reply(const ReplyHandle& h, const void* data, std::size_t len) {
    std::vector<unsigned char> out(sizeof(int32_t) + len);
    int32_t status = 0;
    std::memcpy(out.data(), &status, sizeof(status));
    if (len) std::memcpy(out.data() + sizeof(status), data, len);
    ::sendto(fd_, out.data(), out.size(), MSG_DONTWAIT, reinterpret_cast<const sockaddr*>(&h.addr), h.addr_len);
}

void Server::replyError(const ReplyHandle& h, int error) {
    int32_t status = error;
    ::sendto(fd_, &status, sizeof(status), MSG_DONTWAIT, reinterpret_cast<const sockaddr*>(&h.addr),
             h.addr_len);
}

void Server::close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
        ::unlink(path_.c_str());
    }
}

Client::~Client() { close(); }

bool Client::connect(const char* name, std::string& err) {
    close();
    static unsigned counter = 0;
    server_path_ = socketPath(name);
    my_path_ = "/tmp/cs_client_" + std::to_string(::getpid()) + "_" + std::to_string(counter++) + ".sock";
    fd_ = ::socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd_ < 0) {
        err = std::string("socket: ") + strerror(errno);
        return false;
    }
    sockaddr_un a;
    socklen_t alen;
    fillAddr(a, alen, my_path_);
    ::unlink(my_path_.c_str());
    if (::bind(fd_, reinterpret_cast<sockaddr*>(&a), alen) != 0) {
        err = std::string("bind ") + my_path_ + ": " + strerror(errno);
        close();
        return false;
    }
    if (::access(server_path_.c_str(), F_OK) != 0) {
        err = "server socket " + server_path_ + " not found (is cs_isolator running?)";
        close();
        return false;
    }
    return true;
}

bool Client::connected() const { return fd_ >= 0; }

int Client::send(const void* msg, std::size_t len, void* reply, std::size_t reply_cap, uint32_t timeout_ms,
                 std::size_t* reply_len) {
    if (fd_ < 0) return ENOTCONN;
    std::vector<unsigned char> in(sizeof(int32_t) + reply_cap + 1);
    while (::recv(fd_, in.data(), in.size(), MSG_DONTWAIT) > 0) {
        // drop late replies to earlier timed-out requests
    }
    sockaddr_un a;
    socklen_t alen;
    fillAddr(a, alen, server_path_);
    if (::sendto(fd_, msg, len, 0, reinterpret_cast<sockaddr*>(&a), alen) < 0) return errno;
    uint64_t deadline = monoMs() + (timeout_ms ? timeout_ms : 60000);
    for (;;) {
        uint64_t now = monoMs();
        if (now >= deadline) return ETIMEDOUT;
        pollfd p{fd_, POLLIN, 0};
        int r = ::poll(&p, 1, static_cast<int>(deadline - now));
        if (r < 0) {
            if (errno == EINTR) continue;
            return errno;
        }
        if (r == 0) return ETIMEDOUT;
        ssize_t n = ::recv(fd_, in.data(), in.size(), 0);
        if (n < static_cast<ssize_t>(sizeof(int32_t))) continue;
        int32_t status;
        std::memcpy(&status, in.data(), sizeof(status));
        if (status != 0) return status;
        std::size_t payload = static_cast<std::size_t>(n) - sizeof(int32_t);
        std::size_t copy = std::min(payload, reply_cap);
        if (copy) std::memcpy(reply, in.data() + sizeof(int32_t), copy);
        if (reply_len) *reply_len = copy;
        return 0;
    }
}

void Client::close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
        ::unlink(my_path_.c_str());
    }
}
#endif

}  // namespace cs::ipc
