// The socket seam. Server code talks only to this header; the Linux bodies are transport_epoll.cpp.
//
// Windows: SockHandle becomes SOCKET, Poller is backed by wepoll (an epoll shim over AFD) or a
// WSAPoll loop, wake() by a loopback socket pair, and sock:: by Winsock with ioctlsocket(FIONBIO).
// Nothing above this line of abstraction includes a POSIX header.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include "bytes.h"

namespace within::net {

using SockHandle = int;
constexpr SockHandle kBadSock = -1;

enum PollFlags : uint32_t { kReadable = 1, kWritable = 2, kHangup = 4 };
constexpr uint64_t kWakeToken = 0;  // reserved: Poller::wake() surfaces as this token

struct PollEvent {
    uint64_t token;
    uint32_t flags;
};

class Poller {
public:
    virtual ~Poller() = default;
    // Level-triggered. interest is a mask of kReadable / kWritable.
    virtual bool add(SockHandle h, uint64_t token, uint32_t interest) = 0;
    virtual bool modify(SockHandle h, uint64_t token, uint32_t interest) = 0;
    virtual void remove(SockHandle h) = 0;
    virtual int wait(PollEvent* out, int max, int timeoutMs) = 0;
    virtual void wake() = 0;  // thread-safe; makes a blocked wait() return a kWakeToken event
};
std::unique_ptr<Poller> makePoller();

namespace sock {

enum class Io { Ok, WouldBlock, Closed, Error };
struct ConstBuf {
    const uint8_t* p;
    size_t n;
};

// Binds and listens (nonblocking). addr may be empty (any), a literal or a name.
SockHandle listenTcp(const std::string& addr, uint16_t port, int backlog, std::string& err, uint16_t* boundPort);
// Nonblocking accept; kBadSock means nothing to accept (or a transient error). peer is "ip:port".
SockHandle acceptNb(SockHandle listener, std::string& peer);
size_t recvNb(SockHandle h, uint8_t* buf, size_t n, Io& st);
size_t sendvNb(SockHandle h, const ConstBuf* bufs, int count, Io& st);
void closeSock(SockHandle h);
// At once: what the peer has not taken yet is dropped, and the system does not go on offering it.
void abortSock(SockHandle h);

// Blocking-with-timeout client calls for a WORKER thread (never the IO thread). `stop`, when set,
// aborts promptly. connectTcp resolves host and returns kBadSock on any failure; sendAll sends the
// whole buffer; recvSome appends at least one byte (up to cap) and is false on close/error/timeout.
SockHandle connectTcp(const std::string& host, uint16_t port, int timeoutMs, const std::atomic<bool>& stop);
bool sendAll(SockHandle h, const uint8_t* p, size_t n, int timeoutMs, const std::atomic<bool>& stop);
bool recvSome(SockHandle h, Bytes& into, size_t cap, int timeoutMs, const std::atomic<bool>& stop);

}  // namespace sock
}  // namespace within::net
