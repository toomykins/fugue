#include "lidgren.h"
#include <algorithm>
#include <chrono>
#include <netdb.h>
#include <poll.h>
#include <random>
#include <sys/socket.h>
#include <unistd.h>
#include "json.h"

namespace robust {
namespace {

enum : int {
    kLibrary = 128,
    kPing = 129,
    kPong,
    kConnect,
    kConnectResponse,
    kEstablished,
    kAcknowledge,
    kDisconnect,
    kExpandRequest = 140,
    kExpandSuccess,
};
constexpr size_t kMtu = 700;
constexpr double kTimeout = 25, kConnectInterval = 3, kGroupTimeout = 30;
constexpr int kConnectAttempts = 5;
constexpr size_t kMaxGroup = 64 << 20, kMaxHeld = 128 << 20, kMaxGroups = 64;  // a lobby's picture can take 21 MB
constexpr std::string_view kApp = "RobustToolbox";

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

int deliveryOf(int type) { return type >= 67 ? 67 : type >= 35 ? 35 : type >= 34 ? 34 : type >= 2 ? 2 : 1; }

void header(Bytes& out, int type, int sequence, bool fragment, size_t bits) {
    out.insert(out.end(), {uint8_t(type), uint8_t(sequence << 1 | int(fragment)), uint8_t(sequence >> 7), uint8_t(bits),
                           uint8_t(bits >> 8)});
}

}  // namespace

Connection::Connection(const std::string& host, int port) : start_(now()) {
    addrinfo hints{}, *found = nullptr;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &found) != 0 || !found)
        throw std::runtime_error("cannot find " + host);
    for (addrinfo* a = found; a && fd_ < 0; a = a->ai_next) {
        fd_ = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
        if (fd_ >= 0 && ::connect(fd_, a->ai_addr, a->ai_addrlen) != 0) ::close(fd_), fd_ = -1;
    }
    freeaddrinfo(found);
    if (fd_ < 0) throw std::runtime_error("cannot reach " + host);
    int size = 4 << 20;
    setsockopt(fd_, SOL_SOCKET, SO_RCVBUF, &size, sizeof size);
    std::random_device random;
    id_ = uint64_t(random()) << 32 | random();
}

Connection::~Connection() {
    if (state_ == State::Connected) close("Client closed");
    if (fd_ >= 0) ::close(fd_);
}

void Connection::raw(const Bytes& packet) {
    if (loss > 0 && double((lossSeed_ = lossSeed_ * 1103515245 + 12345) >> 16 & 0x7FFF) / 0x8000 < loss) return;
    (void)!::send(fd_, packet.data(), packet.size(), MSG_NOSIGNAL);
}

void Connection::writeLibrary(int type, const BitWriter& w) {
    Bytes p;
    header(p, type, 0, false, w.bits);
    p.insert(p.end(), w.data.begin(), w.data.end());
    raw(p);
}

void Connection::flush() {
    if (!out_.empty()) raw(out_);
    out_.clear();
}

void Connection::write(int type, int sequence, const Packet& p) {
    BitWriter h;
    if (p.group)
        h.varU32(uint32_t(p.group))
            .varU32(uint32_t(p.totalBits))
            .varU32(uint32_t(p.chunkSize))
            .varU32(uint32_t(p.chunk));
    if (out_.size() + 5 + h.data.size() + p.data.size() > kMtu) flush();
    header(out_, type, sequence, p.group != 0, p.bits + h.bits);
    out_.insert(out_.end(), h.data.begin(), h.data.end());
    out_.insert(out_.end(), p.data.begin(), p.data.end());
}

void Connection::send(BitWriter m, Delivery delivery, int channel) {
    if (state_ != State::Connected) return;
    int type = int(delivery) + channel;
    auto& queue = senders_[type].queue;
    constexpr size_t chunk = kMtu - 5 - 20;
    if (m.data.size() + 5 <= kMtu) {
        queue.push_back({std::move(m.data), m.bits});
        return;
    }
    group_ = group_ % 65533 + 1;
    for (size_t at = 0, n = 0; at < m.data.size(); at += chunk, n++) {
        size_t size = std::min(chunk, m.data.size() - at);
        Bytes part(m.data.begin() + ptrdiff_t(at), m.data.begin() + ptrdiff_t(at + size));
        queue.push_back(
            {std::move(part), std::min(size * 8, m.bits - at * 8), group_, int(m.bits), int(chunk), int(n)});
    }
}

void Connection::close(std::string_view reason) {
    if (state_ == State::Closed) return;
    // Nobody will resend it, and without it the server keeps the player for another half minute.
    for (int i = 0; i < 3; i++) writeLibrary(kDisconnect, BitWriter().string(reason));
    state_ = State::Closed;
    reason_ = reason;
}

void Connection::poll(int waitMs) {
    if (state_ == State::Closed) return;
    heartbeat();
    pollfd p{fd_, POLLIN, 0};
    if (::poll(&p, 1, waitMs) > 0) {
        uint8_t buffer[65536];
        for (int i = 0; i < 1024 && state_ != State::Closed; i++) {
            ssize_t n = recv(fd_, buffer, sizeof buffer, MSG_DONTWAIT);
            if (n < 0) break;
            if (loss > 0 && double((lossSeed_ = lossSeed_ * 1103515245 + 12345) >> 16 & 0x7FFF) / 0x8000 < loss)
                continue;
            receive(buffer, size_t(n));
        }
    }
    if (state_ != State::Closed) heartbeat();
}

void Connection::heartbeat() {
    double t = now();
    if (state_ == State::Connecting) {
        if (t - connectAt_ < kConnectInterval) return;
        if (attempts_++ >= kConnectAttempts) {
            state_ = State::Closed;
            reason_ = "no response from the server";
            return;
        }
        connectAt_ = t;
        writeLibrary(kConnect, BitWriter().string(kApp).u64(id_).f32(float(t - start_)));
        return;
    }
    if (t > deadline_) return close("Connection timed out");
    if (t - pingAt_ > 1) {
        pingAt_ = t;
        writeLibrary(kPing, BitWriter().u8(++ping_));
    }
    for (size_t at = 0; at < acks_.size();) {
        size_t n = std::min((kMtu - 5) / 3, acks_.size() - at);
        if (out_.size() + 5 + n * 3 > kMtu) flush();
        header(out_, kAcknowledge, 0, false, n * 24);
        for (size_t i = 0; i < n; i++, at++)
            out_.insert(out_.end(), {acks_[at].first, uint8_t(acks_[at].second), uint8_t(acks_[at].second >> 8)});
    }
    acks_.clear();
    double resend = 0.025 + rtt_ * 2.1;
    for (auto& [type, s] : senders_) {
        bool reliable = type >= int(Delivery::ReliableUnordered);
        if (reliable) {
            for (int q = s.start; q != s.next; q = (q + 1) % kSequences) {
                Sent& m = s.window[size_t(q % kWindow)];
                if (m.acked || t - m.at < resend) continue;
                m.at = t;
                write(type, q, m.packet);
            }
        }
        while (!s.queue.empty()) {
            if (reliable && (s.next - s.start + kSequences) % kSequences >= kWindow) break;
            Packet p = std::move(s.queue.front());
            s.queue.pop_front();
            write(type, s.next, p);
            if (reliable) s.window[size_t(s.next % kWindow)] = {std::move(p), t, false};
            s.next = (s.next + 1) % kSequences;
        }
    }
    flush();
    std::erase_if(groups_, [&](const auto& g) { return t - g.second.at > kGroupTimeout; });
}

void Connection::receive(const uint8_t* d, size_t n) {
    for (size_t at = 0; n - at >= 5 && state_ != State::Closed;) {
        int type = d[at];
        int sequence = d[at + 1] >> 1 | d[at + 2] << 7;
        bool fragment = d[at + 1] & 1;
        size_t bits = size_t(d[at + 3] | d[at + 4] << 8), size = (bits + 7) / 8;
        at += 5;
        if (size > n - at) return;
        if (type >= kLibrary)
            library(type, d + at, size);
        else if (type > 0 && type < 99 && state_ == State::Connected)
            user(type, sequence, fragment, d + at, bits);
        at += size;
    }
    if (state_ == State::Connected) deadline_ = now() + kTimeout;
}

void Connection::library(int type, const uint8_t* d, size_t n) {
    BitReader r(d, n * 8);
    double t = now();
    try {
        switch (type) {
            case kConnectResponse:
                if (state_ == State::Connecting) {
                    if (r.string() != kApp) return close("Wrong application identifier!");
                    state_ = State::Connected;
                    deadline_ = t + kTimeout * 2;
                }
                writeLibrary(kEstablished, BitWriter().f32(float(t - start_)));
                break;
            case kDisconnect:
                state_ = State::Closed;
                reason_ = r.string();
                if (const std::string plain = jsonField(reason_, "reason"); !plain.empty()) reason_ = plain;
                break;
            case kPing: writeLibrary(kPong, BitWriter().u8(r.u8()).f32(float(t - start_))); break;
            case kPong:
                if (r.u8() == ping_) rtt_ = rtt_ * 0.7 + (t - pingAt_) * 0.3;
                break;
            case kAcknowledge:
                for (size_t i = 0; i + 3 <= n; i += 3) acknowledge(d[i], d[i + 1] | d[i + 2] << 8);
                break;
            case kExpandRequest: writeLibrary(kExpandSuccess, BitWriter().u32(uint32_t(n))); break;
        }
    } catch (const std::runtime_error&) {
        // A malformed packet is dropped, as one that never arrived.
    }
}

void Connection::acknowledge(int type, int sequence) {
    auto it = senders_.find(type);
    if (it == senders_.end() || type < int(Delivery::ReliableUnordered) || sequence >= kSequences) return;
    Sender& s = it->second;
    if ((sequence - s.start + kSequences) % kSequences >= (s.next - s.start + kSequences) % kSequences) return;
    s.window[size_t(sequence % kWindow)] = {};
    while (s.start != s.next && s.window[size_t(s.start % kWindow)].acked) s.start = (s.start + 1) % kSequences;
}

void Connection::user(int type, int sequence, bool fragment, const uint8_t* d, size_t bits) {
    if (sequence >= kSequences) return;
    acks_.push_back({uint8_t(type), uint16_t(sequence)});
    auto packet = [&] { return Packet{Bytes(d, d + (bits + 7) / 8), bits, fragment ? 1 : 0}; };
    int delivery = deliveryOf(type);
    const bool reliable = delivery >= int(Delivery::ReliableUnordered);
    if (delivery == int(Delivery::Unreliable)) return release(packet(), fragment, reliable);
    Receiver& r = receivers_[type];
    int ahead = (sequence - r.next + kSequences + kSequences / 2) % kSequences - kSequences / 2;
    if (ahead < 0) return;
    if (delivery == int(Delivery::UnreliableSequenced) || delivery == int(Delivery::ReliableSequenced)) {
        r.next = (sequence + 1) % kSequences;
        return release(packet(), fragment, reliable);
    }
    if (ahead >= kWindow) return;
    size_t slot = size_t(sequence % kWindow);
    if (r.early[slot]) return;
    bool ordered = delivery == int(Delivery::ReliableOrdered);
    r.early[slot] = true;
    if (ordered)
        r.held[slot] = std::make_unique<Packet>(packet());
    else
        release(packet(), fragment, reliable);
    while (r.early[size_t(r.next % kWindow)] && state_ == State::Connected) {
        size_t s = size_t(r.next % kWindow);
        r.early[s] = false;
        r.next = (r.next + 1) % kSequences;
        if (auto p = std::move(r.held[s])) release(std::move(*p), p->group != 0, reliable);
    }
}

void Connection::release(Packet p, bool fragment, bool reliable) {
    if (!fragment) {
        if (onMessage) onMessage(BitReader(p.data.data(), p.bits), reliable);
        return;
    }
    Group done;
    try {
        BitReader r(p.data.data(), p.data.size() * 8);
        int id = int(r.varU32());
        size_t bits = r.varU32(), chunk = r.varU32(), n = r.varU32();
        size_t bytes = (bits + 7) / 8, size = r.left() / 8;
        if (!bytes || bytes > kMaxGroup || !chunk) return;
        size_t count = (bytes + chunk - 1) / chunk;
        if (n >= count || size != std::min(chunk, bytes - n * chunk)) return;
        if (!groups_.count(id)) {
            size_t held = bytes;
            for (auto& [other, g] : groups_) held += g.data.size();
            while (!groups_.empty() && (groups_.size() >= kMaxGroups || held > kMaxHeld)) {
                const auto oldest = std::min_element(groups_.begin(), groups_.end(),
                                                     [](auto& a, auto& b) { return a.second.at < b.second.at; });
                held -= oldest->second.data.size();
                groups_.erase(oldest);
            }
        }
        Group& g = groups_[id];
        if (g.data.empty() || g.totalBits != int(bits) || g.chunkSize != int(chunk)) {
            g = {Bytes(bytes), std::vector<bool>(count), 0, int(bits), int(chunk), 0};
        }
        g.at = now();
        if (g.have[n]) return;
        g.have[n] = true;
        std::string part = r.bytes(size);
        std::copy(part.begin(), part.end(), g.data.begin() + ptrdiff_t(n * chunk));
        if (++g.count < count) return;
        done = std::move(g);
        groups_.erase(id);
    } catch (const std::runtime_error&) { return; }
    if (onMessage) onMessage(BitReader(done.data.data(), size_t(done.totalBits)), reliable);
}

}  // namespace robust
