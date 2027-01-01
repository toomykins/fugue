// Linux transport: epoll + eventfd, plain BSD sockets, all nonblocking.
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <string>
#include "transport.h"

namespace within::net {
namespace {

class EpollPoller final : public Poller {
public:
    EpollPoller() {
        ep_ = ::epoll_create1(EPOLL_CLOEXEC);
        ev_ = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        epoll_event e{};
        e.events = EPOLLIN;
        e.data.u64 = kWakeToken;
        if (ep_ >= 0 && ev_ >= 0) ::epoll_ctl(ep_, EPOLL_CTL_ADD, ev_, &e);
    }
    ~EpollPoller() override {
        if (ev_ >= 0) ::close(ev_);
        if (ep_ >= 0) ::close(ep_);
    }
    bool ok() const { return ep_ >= 0 && ev_ >= 0; }
    bool add(SockHandle h, uint64_t token, uint32_t interest) override {
        return ctl(EPOLL_CTL_ADD, h, token, interest);
    }
    bool modify(SockHandle h, uint64_t token, uint32_t interest) override {
        return ctl(EPOLL_CTL_MOD, h, token, interest);
    }
    void remove(SockHandle h) override { ::epoll_ctl(ep_, EPOLL_CTL_DEL, h, nullptr); }
    int wait(PollEvent* out, int max, int timeoutMs) override {
        epoll_event evs[64];
        if (max > 64) max = 64;
        int n = ::epoll_wait(ep_, evs, max, timeoutMs);
        if (n < 0) return errno == EINTR ? 0 : -1;
        for (int i = 0; i < n; i++) {
            uint32_t f = 0, e = evs[i].events;
            if (e & EPOLLIN) f |= kReadable;
            if (e & EPOLLOUT) f |= kWritable;
            if (e & (EPOLLHUP | EPOLLERR | EPOLLRDHUP)) f |= kHangup;
            out[i] = {evs[i].data.u64, f};
            if (evs[i].data.u64 == kWakeToken) {
                uint64_t v;
                while (::read(ev_, &v, sizeof v) > 0) {}
            }
        }
        return n;
    }
    void wake() override {
        uint64_t one = 1;
        ssize_t r = ::write(ev_, &one, sizeof one);
        (void)r;  // EAGAIN means the counter is already non-zero: a wake is pending
    }

private:
    bool ctl(int op, SockHandle h, uint64_t token, uint32_t interest) {
        epoll_event e{};
        e.events = EPOLLRDHUP;
        if (interest & kReadable) e.events |= EPOLLIN;
        if (interest & kWritable) e.events |= EPOLLOUT;
        e.data.u64 = token;
        return ::epoll_ctl(ep_, op, h, &e) == 0;
    }
    int ep_ = -1, ev_ = -1;
};

std::string peerString(const sockaddr_storage& ss) {
    char host[INET6_ADDRSTRLEN] = "?";
    uint16_t port = 0;
    if (ss.ss_family == AF_INET) {
        auto* a = reinterpret_cast<const sockaddr_in*>(&ss);
        ::inet_ntop(AF_INET, &a->sin_addr, host, sizeof host);
        port = ntohs(a->sin_port);
    } else if (ss.ss_family == AF_INET6) {
        auto* a = reinterpret_cast<const sockaddr_in6*>(&ss);
        ::inet_ntop(AF_INET6, &a->sin6_addr, host, sizeof host);
        port = ntohs(a->sin6_port);
    }
    return std::string(host) + ":" + std::to_string(port);
}

}  // namespace

std::unique_ptr<Poller> makePoller() {
    auto p = std::make_unique<EpollPoller>();
    if (!p->ok()) return nullptr;
    return p;
}

namespace sock {

SockHandle listenTcp(const std::string& addr, uint16_t port, int backlog, std::string& err, uint16_t* boundPort) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    addrinfo* res = nullptr;
    std::string portStr = std::to_string(port);
    int gai = ::getaddrinfo(addr.empty() ? nullptr : addr.c_str(), portStr.c_str(), &hints, &res);
    if (gai != 0) {
        err = std::string("getaddrinfo: ") + ::gai_strerror(gai);
        return kBadSock;
    }
    SockHandle fd = kBadSock;
    for (addrinfo* a = res; a; a = a->ai_next) {
        fd = ::socket(a->ai_family, a->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, a->ai_protocol);
        if (fd < 0) {
            fd = kBadSock;
            continue;
        }
        int one = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        if (::bind(fd, a->ai_addr, a->ai_addrlen) == 0 && ::listen(fd, backlog) == 0) break;
        err = std::string("bind/listen: ") + std::strerror(errno);
        ::close(fd);
        fd = kBadSock;
    }
    ::freeaddrinfo(res);
    if (fd == kBadSock) {
        if (err.empty()) err = "no usable address";
        return kBadSock;
    }
    sockaddr_storage ss{};
    socklen_t sl = sizeof ss;
    if (boundPort && ::getsockname(fd, reinterpret_cast<sockaddr*>(&ss), &sl) == 0) {
        *boundPort = ss.ss_family == AF_INET6 ? ntohs(reinterpret_cast<sockaddr_in6*>(&ss)->sin6_port)
                                              : ntohs(reinterpret_cast<sockaddr_in*>(&ss)->sin_port);
    }
    return fd;
}

SockHandle acceptNb(SockHandle l, std::string& peer) {
    sockaddr_storage ss{};
    socklen_t sl = sizeof ss;
    int fd = ::accept4(l, reinterpret_cast<sockaddr*>(&ss), &sl, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (fd < 0) return kBadSock;
    int one = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    // What waits in the kernel cannot be overtaken, and by default that is up to 4 MB of files in front of every move.
    int unsent = 128 << 10;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NOTSENT_LOWAT, &unsent, sizeof unsent);
    peer = peerString(ss);
    return fd;
}

size_t recvNb(SockHandle h, uint8_t* buf, size_t n, Io& st) {
    for (;;) {
        ssize_t r = ::recv(h, buf, n, 0);
        if (r > 0) {
            st = Io::Ok;
            return size_t(r);
        }
        if (r == 0) {
            st = Io::Closed;
            return 0;
        }
        if (errno == EINTR) continue;
        st = (errno == EAGAIN || errno == EWOULDBLOCK) ? Io::WouldBlock : Io::Error;
        return 0;
    }
}

size_t sendvNb(SockHandle h, const ConstBuf* bufs, int count, Io& st) {
    iovec iov[16];
    if (count > 16) count = 16;
    for (int i = 0; i < count; i++) {
        iov[i].iov_base = const_cast<uint8_t*>(bufs[i].p);
        iov[i].iov_len = bufs[i].n;
    }
    msghdr m{};
    m.msg_iov = iov;
    m.msg_iovlen = size_t(count);
    for (;;) {
        ssize_t r = ::sendmsg(h, &m, MSG_NOSIGNAL);
        if (r >= 0) {
            st = Io::Ok;
            return size_t(r);
        }
        if (errno == EINTR) continue;
        st = (errno == EAGAIN || errno == EWOULDBLOCK) ? Io::WouldBlock : Io::Error;
        return 0;
    }
}

void closeSock(SockHandle h) {
    if (h >= 0) ::close(h);
}
void abortSock(SockHandle h) {
    const linger now{1, 0};
    ::setsockopt(h, SOL_SOCKET, SO_LINGER, &now, sizeof now);
    closeSock(h);
}

// Waits for `events` on fd up to timeoutMs, rechecking `stop` every 200 ms. True only if the fd is
// ready for `events`; false on timeout, stop, hangup or error.
static bool waitFd(int fd, short events, int timeoutMs, const std::atomic<bool>& stop) {
    using clock = std::chrono::steady_clock;
    const auto deadline = clock::now() + std::chrono::milliseconds(timeoutMs);
    for (;;) {
        if (stop.load(std::memory_order_relaxed)) return false;
        const auto remain = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now()).count();
        if (remain <= 0) return false;
        pollfd p{fd, events, 0};
        const int slice = int(remain < 200 ? remain : 200);
        const int r = ::poll(&p, 1, slice);
        if (r > 0) return (p.revents & events) != 0;
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) return false;
    }
}

SockHandle connectTcp(const std::string& host, uint16_t port, int timeoutMs, const std::atomic<bool>& stop) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    if (::getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) return kBadSock;
    SockHandle fd = kBadSock;
    for (addrinfo* a = res; a; a = a->ai_next) {
        if (stop.load(std::memory_order_relaxed)) break;
        fd = ::socket(a->ai_family, a->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, a->ai_protocol);
        if (fd < 0) {
            fd = kBadSock;
            continue;
        }
        int r = ::connect(fd, a->ai_addr, a->ai_addrlen);
        if (r == 0) break;
        if (errno == EINPROGRESS && waitFd(fd, POLLOUT, timeoutMs, stop)) {
            int err = 0;
            socklen_t l = sizeof err;
            if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &l) == 0 && err == 0) break;
        }
        closeSock(fd);
        fd = kBadSock;
    }
    ::freeaddrinfo(res);
    if (fd >= 0) {
        int one = 1;
        ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    }
    return fd;
}

bool sendAll(SockHandle h, const uint8_t* p, size_t n, int timeoutMs, const std::atomic<bool>& stop) {
    size_t sent = 0;
    while (sent < n) {
        ssize_t r = ::send(h, p + sent, n - sent, MSG_NOSIGNAL);
        if (r > 0) {
            sent += size_t(r);
            continue;
        }
        if (r < 0 && errno == EINTR) continue;
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (!waitFd(h, POLLOUT, timeoutMs, stop)) return false;
            continue;
        }
        return false;
    }
    return true;
}

bool recvSome(SockHandle h, Bytes& into, size_t cap, int timeoutMs, const std::atomic<bool>& stop) {
    uint8_t buf[4096];
    size_t want = cap < sizeof buf ? cap : sizeof buf;
    if (want == 0) return false;
    for (;;) {
        ssize_t r = ::recv(h, buf, want, 0);
        if (r > 0) {
            into.insert(into.end(), buf, buf + r);
            return true;
        }
        if (r == 0) return false;  // peer closed
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            if (!waitFd(h, POLLIN, timeoutMs, stop)) return false;
            continue;
        }
        return false;
    }
}

}  // namespace sock
}  // namespace within::net
