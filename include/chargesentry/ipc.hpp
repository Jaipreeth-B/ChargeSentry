// ipc.hpp - request/reply messaging between ChargeSentry processes.
//
// QNX (default when __QNX__ is defined):
//   Server : name_attach() -> /dev/name/local/<name>, a periodic timer that
//            delivers a PULSE to the same channel (so freshness is checked
//            even when no bay sends anything), MsgReceive/MsgReply.
//   Client : name_open() + MsgSend() bounded by TimerTimeout().
//
// Other POSIX hosts (Linux/macOS, for development and CI) or QNX built with
// -DCS_FORCE_POSIX_IPC: Unix datagram sockets in /tmp and poll() timeouts
// emulate the same API so every process and test runs unchanged.
#pragma once

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <string>

#if defined(__QNX__) && !defined(CS_FORCE_POSIX_IPC)
#define CS_IPC_QNX 1
#else
#define CS_IPC_QNX 0
#include <sys/socket.h>
#include <sys/un.h>
#endif

namespace cs::ipc {

struct ReplyHandle {
#if CS_IPC_QNX
    int rcvid = -1;
#else
    sockaddr_un addr{};
    socklen_t addr_len = 0;
#endif
};

struct Incoming {
    enum Kind { Tick, Message, Interrupted, Error } kind = Error;
    ReplyHandle handle;
    const void* data = nullptr;
    std::size_t len = 0;
    int err = 0;
};

class Server {
public:
    Server() = default;
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    // tick_ms: period of the freshness/heartbeat timer.
    bool open(const char* name, uint32_t tick_ms, std::string& err);
    Incoming wait();
    void reply(const ReplyHandle& h, const void* data, std::size_t len);
    void replyError(const ReplyHandle& h, int error);
    void close();

private:
    alignas(8) unsigned char buf_[512]{};
    uint32_t tick_ms_ = 100;
#if CS_IPC_QNX
    void* attach_ = nullptr;  // name_attach_t*
    int chid_ = -1;
    int timer_coid_ = -1;
    timer_t timer_id_{};
    bool timer_valid_ = false;
#else
    int fd_ = -1;
    std::string path_;
    uint64_t next_tick_ms_ = 0;
#endif
};

class Client {
public:
    Client() = default;
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    bool connect(const char* name, std::string& err);
    bool connected() const;
    // Request/reply. Returns 0 on success, otherwise an errno value
    // (ETIMEDOUT, ECONNREFUSED/ENOENT when the server is gone, ...).
    // *reply_len receives the number of reply bytes when non-null.
    int send(const void* msg, std::size_t len, void* reply, std::size_t reply_cap, uint32_t timeout_ms,
             std::size_t* reply_len = nullptr);
    void close();

private:
#if CS_IPC_QNX
    int coid_ = -1;
#else
    int fd_ = -1;
    std::string server_path_;
    std::string my_path_;
#endif
};

}  // namespace cs::ipc
