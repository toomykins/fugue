#include "hublink.h"

#include <algorithm>
#include <chrono>
#include <cstring>

#include "cipher.h"
#include "transport.h"

namespace within::net {
namespace {

long long nowMs() {
    using clock = std::chrono::steady_clock;
    return std::chrono::duration_cast<std::chrono::milliseconds>(clock::now().time_since_epoch()).count();
}

void appendCstr(Bytes& b, const std::string& s) {
    b.insert(b.end(), s.begin(), s.end());
    b.push_back(0);
}

}  // namespace

Bytes encodeCertQuery(const CertQuery& q, uint32_t nonce) {
    Bytes plain;
    put32le(plain, q.cauthKey);
    put32le(plain, q.token);
    appendCstr(plain, q.ckey);
    appendCstr(plain, q.address);
    appendCstr(plain, q.machine);
    appendCstr(plain, "");                                  // world.hub: anonymous server
    appendCstr(plain, "d41d8cd98f00b204e9800998ecf8427e");  // md5("") when no hub_password
    appendCstr(plain, "");                                  // bans
    return encryptBody(plain.data(), plain.size(), nonce);
}

bool decodeHubReply(const Bytes& payload, uint32_t nonce, uint8_t& code, std::string& text) {
    if (payload.empty()) return false;
    Bytes plain;
    bool ok = false;
    if (!decryptBody(payload, nonce, plain, ok) || !ok || plain.empty()) return false;
    code = plain[0];
    text.clear();
    for (size_t i = 1; i < plain.size() && plain[i]; i++) text.push_back(char(plain[i]));
    return true;
}

bool parseHubPorts(const std::string& httpReply, uint16_t& serverPort) {
    const size_t h = httpReply.find("\r\n\r\n");
    const std::string body = h == std::string::npos ? httpReply : httpReply.substr(h + 4);
    // The two ports are 4-5 digit decimal runs ("6001", "20002"); chunk sizes are 1-2 hex chars and
    // so never reach this length. Take the second qualifying run.
    int found = 0;
    for (size_t i = 0; i < body.size();) {
        if (body[i] < '0' || body[i] > '9') {
            i++;
            continue;
        }
        size_t j = i;
        unsigned long v = 0;
        while (j < body.size() && body[j] >= '0' && body[j] <= '9') v = v * 10 + unsigned(body[j++] - '0');
        const size_t len = j - i;
        if (len >= 4 && len <= 5 && v >= 1 && v <= 65535) {
            if (++found == 2) {
                serverPort = uint16_t(v);
                return true;
            }
        }
        i = j;
    }
    return false;
}

namespace {

// Reads/writes dtclink frames [u16 type BE][u16 len BE][payload] over a blocking socket.
struct FrameIo {
    SockHandle fd;
    long long deadlineMs;
    const std::atomic<bool>& stop;
    Bytes buf;
    size_t pos = 0;

    int left() const { return int(std::max(0LL, deadlineMs - nowMs())); }
    bool read(uint16_t& type, Bytes& payload) {
        for (;;) {
            if (buf.size() - pos >= 4) {
                const uint16_t t = uint16_t(buf[pos] << 8 | buf[pos + 1]);
                const uint16_t len = uint16_t(buf[pos + 2] << 8 | buf[pos + 3]);
                if (buf.size() - pos >= size_t(4) + len) {
                    type = t;
                    payload.assign(buf.begin() + pos + 4, buf.begin() + pos + 4 + len);
                    pos += size_t(4) + len;
                    return true;
                }
            }
            if (pos == buf.size()) {
                buf.clear();
                pos = 0;
            }
            if (!left() || !sock::recvSome(fd, buf, 65536, left(), stop)) return false;
        }
    }
    bool write(uint16_t type, const Bytes& payload) {
        Bytes f;
        put16be(f, type);
        put16be(f, uint16_t(payload.size()));
        f.insert(f.end(), payload.begin(), payload.end());
        return sock::sendAll(fd, f.data(), f.size(), left(), stop);
    }
};

}  // namespace

CertResult certifyOnce(const std::string& host, uint16_t port, const CertQuery& q, int timeoutMs,
                       const std::atomic<bool>& stop) {
    CertResult r;  // Unavailable by default: a transport failure
    SockHandle fd = sock::connectTcp(host, port, timeoutMs, stop);
    if (fd == kBadSock) {
        r.why = "hub connect failed";
        return r;
    }
    struct Closer {
        SockHandle f;
        ~Closer() { sock::closeSock(f); }
    } closer{fd};

    FrameIo io{fd, nowMs() + timeoutMs, stop, {}, 0};
    uint16_t type = 0;
    Bytes payload;

    // The hub opens with its 0x0042 challenge; the server-role (anonymous) side sends no answer to it.
    if (!io.read(type, payload)) {
        r.why = "no hub challenge";
        return r;
    }
    if (type != 0x0042 || payload.size() < 16) {
        r.why = "unexpected hub challenge";
        return r;
    }
    const uint32_t nonce = get32le(payload.data() + 12);

    static const Bytes kHello{0x02, 0x00, 0x01, 0x00, 0x04, 0x02, 0x94, 0x06, 0x00};
    static const Bytes kAck7b{0x04, 0x02, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00};
    if (!io.write(0x00db, kHello) || !io.write(0x00ee, {}) || !io.write(0x007b, kAck7b) ||
        !io.write(0x0048, encodeCertQuery(q, nonce))) {
        r.why = "send to hub failed";
        return r;
    }

    for (int i = 0; i < 64; i++) {
        if (!io.read(type, payload)) {
            r.why = "no hub reply";
            return r;
        }
        if (type != 0x0043) continue;  // advertisements/acks before the verdict
        uint8_t code = 0;
        std::string text;
        if (!decodeHubReply(payload, nonce, code, text)) {
            r.verdict = CertVerdict::Refused;
            r.why = "bad hub reply";
            return r;
        }
        std::string certStr = text.substr(0, text.find(';'));
        if (int8_t(code) > 0 && !certStr.empty()) {
            r.verdict = CertVerdict::Certified;
            r.certStr = std::move(certStr);
        } else {
            r.verdict = CertVerdict::Refused;
            r.why = text.empty() ? "refused" : text;
            for (char& c : r.why)
                if (uint8_t(c) < 0x20 || uint8_t(c) > 0x7e) c = '?';  // it goes into the log
        }
        return r;
    }
    r.why = "no verdict from hub";
    return r;
}

std::string addressGroup(const std::string& address) {
    if (address.find(':') == std::string::npos) return address;
    std::vector<std::string> before, after, *to = &before;
    for (size_t at = 0; at <= address.size();) {
        const size_t end = std::min(address.find(':', at), address.size());
        if (end > at)
            to->push_back(address.substr(at, end - at));
        else if (at)
            to = &after;
        at = end + 1;
    }
    while (before.size() + after.size() < 8) before.push_back("0");
    before.insert(before.end(), after.begin(), after.end());
    return before[0] + ':' + before[1] + ':' + before[2] + ':' + before[3];
}

HubCertifier::HubCertifier(std::string host, uint16_t port, int timeoutMs, Done done, size_t perAddress, int workers)
    : host_(std::move(host)), cfgPort_(port), timeoutMs_(timeoutMs), done_(std::move(done)), perAddress_(perAddress) {
    if (workers < 1) workers = 1;
    for (int i = 0; i < workers; i++) workers_.emplace_back([this] { workerLoop(); });
}

HubCertifier::~HubCertifier() {
    stop_.store(true);
    cv_.notify_all();
    for (auto& t : workers_)
        if (t.joinable()) t.join();
}

bool HubCertifier::submit(ConnId id, uint32_t gen, CertQuery q, int maxWaitMs) {
    {
        std::lock_guard<std::mutex> g(mu_);
        if (stop_.load() || queue_.size() >= kMaxQueue) return false;
        std::string from = addressGroup(q.address);
        size_t& asking = asking_[from];
        if (asking >= perAddress_) return false;
        asking++;
        queue_.push_back({id, gen, std::move(q), std::move(from), nowMs() + maxWaitMs});
    }
    cv_.notify_one();
    return true;
}

uint16_t HubCertifier::resolvePort() {
    {
        std::lock_guard<std::mutex> g(mu_);
        if (portResolved_) return resolvedPort_;
    }
    uint16_t p = cfgPort_;
    if (p == 0) {
        p = 20002;  // fallback if /HubPorts cannot be read
        SockHandle fd = sock::connectTcp("www.byond.com", 80, timeoutMs_, stop_);
        if (fd != kBadSock) {
            static const char* kReq =
                "GET /HubPorts HTTP/1.1\r\nHost: www.byond.com\r\nAccept: */*\r\n"
                "User-Agent: within\r\nConnection: close\r\n\r\n";
            if (sock::sendAll(fd, reinterpret_cast<const uint8_t*>(kReq), std::strlen(kReq), timeoutMs_, stop_)) {
                Bytes resp;
                const long long end = nowMs() + timeoutMs_;
                for (long long left; resp.size() < 8192 && (left = end - nowMs()) > 0;)
                    if (!sock::recvSome(fd, resp, 65536, int(left), stop_)) break;
                uint16_t sp = 0;
                if (parseHubPorts(std::string(resp.begin(), resp.end()), sp)) p = sp;
            }
            sock::closeSock(fd);
        }
    }
    {
        std::lock_guard<std::mutex> g(mu_);
        resolvedPort_ = p;
        portResolved_ = true;
    }
    return p;
}

void HubCertifier::workerLoop() {
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [this] { return stop_.load() || !queue_.empty(); });
            if (stop_.load()) return;
            job = std::move(queue_.front());
            queue_.pop_front();
        }
        CertResult r;
        r.why = "waited too long for the hub";
        if (nowMs() < job.expiresMs) {
            const uint16_t port = resolvePort();
            r = certifyOnce(host_, port, job.q, timeoutMs_, stop_);
        }
        {
            std::lock_guard<std::mutex> g(mu_);
            if (const auto it = asking_.find(job.from); --it->second == 0) asking_.erase(it);
        }
        if (!stop_.load()) done_(job.id, job.gen, std::move(r));
    }
}

}  // namespace within::net
