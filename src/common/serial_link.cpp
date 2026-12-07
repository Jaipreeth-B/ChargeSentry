#include "chargesentry/serial_link.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "chargesentry/clock.hpp"

namespace cs {

namespace {

speed_t baudConstant(int baud) {
    switch (baud) {
        case 9600: return B9600;
        case 19200: return B19200;
        case 38400: return B38400;
        case 57600: return B57600;
        default: return B115200;
    }
}

bool setNonBlocking(int fd) {
    // Set O_NONBLOCK with fcntl() after open(): QNX SDP 8.0 known issue
    // 2948555 shows some devices ignore O_NONBLOCK given to open().
    int fl = fcntl(fd, F_GETFL);
    return fl != -1 && fcntl(fd, F_SETFL, fl | O_NONBLOCK) == 0;
}

void drain(int fd) {
    char tmp[256];
    while (::read(fd, tmp, sizeof(tmp)) > 0) {
    }
}

bool configureTty(int fd, int baud, std::string& err) {
    termios t{};
    if (tcgetattr(fd, &t) != 0) {
        err = std::string("tcgetattr: ") + strerror(errno);
        return false;
    }
    // Raw mode, by hand (portable; avoids relying on cfmakeraw()).
    t.c_iflag &= ~static_cast<tcflag_t>(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL |
                                        IXON | IXOFF | IXANY);  // no XON/XOFF: known issue 2967436
    t.c_oflag &= ~static_cast<tcflag_t>(OPOST);
    t.c_lflag &= ~static_cast<tcflag_t>(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    t.c_cflag &= ~static_cast<tcflag_t>(CSIZE | PARENB | CSTOPB);
    t.c_cflag |= CS8 | CREAD | CLOCAL;
#ifdef CRTSCTS
    t.c_cflag &= ~static_cast<tcflag_t>(CRTSCTS);
#endif
#ifdef IHFLOW
    t.c_cflag &= ~static_cast<tcflag_t>(IHFLOW | OHFLOW);  // QNX hardware flow control bits
#endif
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    cfsetispeed(&t, baudConstant(baud));
    cfsetospeed(&t, baudConstant(baud));
    if (tcsetattr(fd, TCSANOW, &t) != 0) {
        err = std::string("tcsetattr: ") + strerror(errno);
        return false;
    }
    tcflush(fd, TCIOFLUSH);
    return true;
}

int openFifo(const std::string& path, std::string& err) {
    if (mkfifo(path.c_str(), 0660) != 0 && errno != EEXIST) {
        err = "mkfifo " + path + ": " + strerror(errno);
        return -1;
    }
    // O_RDWR keeps our own reference to both ends: no ENXIO when the peer
    // is absent, no EOF/SIGPIPE storms when the peer restarts.
    int fd = ::open(path.c_str(), O_RDWR);
    if (fd < 0) err = "open " + path + ": " + strerror(errno);
    return fd;
}

}  // namespace

SerialLink::~SerialLink() { close(); }

bool SerialLink::open(const std::string& spec, int baud, bool role_is_controller, std::string& err) {
    close();
    if (spec.empty() || spec == "none") {
        mode_ = Mode::None;
        return true;
    }
    if (spec.rfind("fifo:", 0) == 0) {
        std::string base = spec.substr(5);
        int cmd = openFifo(base + ".cmd", err);
        if (cmd < 0) return false;
        int ack = openFifo(base + ".ack", err);
        if (ack < 0) {
            ::close(cmd);
            return false;
        }
        setNonBlocking(cmd);
        setNonBlocking(ack);
        if (role_is_controller) {
            wfd_ = cmd;
            rfd_ = ack;
        } else {
            wfd_ = ack;
            rfd_ = cmd;
        }
        drain(rfd_);  // discard anything left from an earlier run
        mode_ = Mode::Fifo;
        return true;
    }
    int fd = ::open(spec.c_str(), O_RDWR | O_NOCTTY);
    if (fd < 0) {
        err = "open " + spec + ": " + strerror(errno) +
              " (QNX: is devc-serusb running? try `ls /dev/serusb*`)";
        return false;
    }
    if (!configureTty(fd, baud, err)) {
        ::close(fd);
        return false;
    }
    setNonBlocking(fd);
    rfd_ = wfd_ = fd;
    mode_ = Mode::Device;
    return true;
}

void SerialLink::close() {
    if (rfd_ >= 0) ::close(rfd_);
    if (wfd_ >= 0 && wfd_ != rfd_) ::close(wfd_);
    rfd_ = wfd_ = -1;
    mode_ = Mode::None;
}

bool SerialLink::write(const char* data, std::size_t len) {
    if (mode_ == Mode::None) return true;
    if (wfd_ < 0) return false;
    std::size_t off = 0;
    uint64_t deadline = monoMs() + 20;  // never stall the decision loop
    while (off < len) {
        ssize_t n = ::write(wfd_, data + off, len - off);
        if (n > 0) {
            off += static_cast<std::size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && off > 0 && monoMs() < deadline) {
            pollfd p{wfd_, POLLOUT, 0};
            ::poll(&p, 1, 5);
            continue;  // finish a partially written line
        }
        return false;
    }
    return true;
}

long SerialLink::read(char* buf, std::size_t cap, int timeout_ms) {
    if (mode_ == Mode::None) {
        sleepMs(static_cast<uint32_t>(timeout_ms > 0 ? timeout_ms : 0));
        return 0;
    }
    if (rfd_ < 0) return -1;
    pollfd p{rfd_, POLLIN, 0};
    int r = ::poll(&p, 1, timeout_ms);
    if (r < 0) return errno == EINTR ? 0 : -1;
    if (r == 0) return 0;
    ssize_t n = ::read(rfd_, buf, cap);
    if (n < 0) return (errno == EAGAIN || errno == EINTR) ? 0 : -1;
    return static_cast<long>(n);
}

}  // namespace cs
