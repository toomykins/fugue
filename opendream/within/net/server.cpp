#include "server.h"
#include <utility>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include "cipher.h"
#include "link.h"
#include "platform.h"

namespace within::net {

using Clock = std::chrono::steady_clock;

constexpr size_t kMaxHelloBacklog = 4096;

struct Server::Conn {
    ConnId id = 0;
    SockHandle fd = kBadSock;
    std::string peer;

    // IO thread only.
    FrameParser parser{FrameParser::Mode::Plain, kMaxPayload};  // bytes are buffered as they arrive, never on a claim
    State state = State::AwaitHello;
    ClientHandshake hs;
    uint32_t base = 0;
    Bytes nonce;  // of the login that is awaited; empty when it could be guessed
    Clock::time_point deadline;
    uint32_t interest = kReadable;
    bool wantOut = false, paused = false;

    // Remote account certification, IO thread only.
    struct PendingCert {
        LoginBlob blob;
        bool answered = false;
        std::vector<Frame> held;  // frames the client sent after 0x0036, replayed after admission
        size_t heldBytes = 0;
    };
    std::unique_ptr<PendingCert> cert;
    uint32_t certGen = 0;     // bumped per challenge; a stale hub result for an old gen is dropped
    std::string certifiedAs;  // certIdentity of the login the hub certified on this connection
    std::deque<Bytes> staged;
    size_t stagedOff = 0;

    // Shared with the game thread.
    std::atomic<uint32_t> key{0};
    std::atomic<bool> established{false}, closed{false}, topic{false}, askedRelogin{false},
        unread{false};  // dropped for not reading, so what waits for it is not worth keeping
    std::atomic<uint32_t> topicsPending{0};
    std::atomic<size_t> outBytes{0};
    std::atomic<bool> flushQueued{false};
    std::shared_ptr<InboundCredit> credit = std::make_shared<InboundCredit>();
    std::mutex mu;
    std::deque<Bytes> out;
};

Server::Server(ServerConfig cfg) : cfg_(std::move(cfg)) {}
Server::~Server() { stop(); }

bool Server::listen(std::string& err) {
    poller_ = makePoller();
    if (!poller_) {
        err = "cannot create poller";
        return false;
    }
    listener_ = sock::listenTcp(cfg_.bindAddr, cfg_.port, cfg_.backlog, err, &port_);
    if (listener_ == kBadSock) return false;
    if (!cfg_.hubHost.empty()) {
        certifier_ = std::make_unique<HubCertifier>(
            cfg_.hubHost, cfg_.hubPort, cfg_.hubTimeoutMs,
            [this](ConnId id, uint32_t gen, CertResult r) {
                {
                    std::lock_guard<std::mutex> g(reqMu_);
                    certDone_.emplace_back(id, gen, std::move(r));
                }
                if (poller_) poller_->wake();
            },
            cfg_.certsPerAddress);
    }
    return poller_->add(listener_, 1, kReadable);
}

void Server::start() {
    io_ = std::thread([this] { run(); });
}

void Server::stop() {
    if (!io_.joinable()) {
        if (listener_ != kBadSock) {
            sock::closeSock(listener_);
            listener_ = kBadSock;
        }
        return;
    }
    stop_ = true;
    poller_->wake();
    io_.join();
    certifier_.reset();  // joins its workers; poller_ outlives it, so a last wake() is safe
}

std::shared_ptr<Server::Conn> Server::find(ConnId id) const {
    std::lock_guard<std::mutex> g(mu_);
    auto it = conns_.find(id);
    return it == conns_.end() ? nullptr : it->second;
}

void Server::push(Event&& e) {
    std::lock_guard<std::mutex> g(evMu_);
    events_.push_back(std::move(e));
}

size_t Server::poll(std::vector<Event>& out) {
    std::vector<Event> got;
    {
        std::lock_guard<std::mutex> g(evMu_);
        got.swap(events_);
    }
    bool resumed = false;
    for (auto& e : got) {
        if (e.kind != Event::Kind::Frame || !e.credit) continue;
        uint32_t prev = e.credit->events.fetch_sub(1);
        uint64_t prevBytes = e.credit->bytes.fetch_sub(e.body.size());
        if (prev == cfg_.maxPendingEvents / 2 + 1 ||
            (prevBytes > cfg_.maxPendingBytes / 2 && prevBytes - e.body.size() <= cfg_.maxPendingBytes / 2))
            resumed = true;  // crossed a resume threshold
    }
    if (resumed && poller_) poller_->wake();  // a paused connection may be able to read again
    size_t n = got.size();
    for (auto& e : got) out.push_back(std::move(e));
    return n;
}

void Server::requestFlush(const std::shared_ptr<Conn>& c) {
    if (c->flushQueued.exchange(true)) return;
    {
        std::lock_guard<std::mutex> g(reqMu_);
        flushReq_.push_back(c->id);
    }
    if (batching_)
        wakeOwed_ = true;
    else
        poller_->wake();
}

void Server::endBatch() {
    batching_ = false;
    if (std::exchange(wakeOwed_, false)) poller_->wake();
}

bool Server::send(ConnId id, uint16_t type, const Bytes& plain) {
    auto c = find(id);
    if (!c || c->closed || !c->established.load(std::memory_order_acquire)) return false;
    Bytes frame;
    Bytes enc = encryptBody(plain, c->key.load(std::memory_order_relaxed));
    if (!appendFrame(frame, type, enc)) return false;
    size_t sz = frame.size();
    if (c->outBytes.load() + sz > cfg_.maxOutBytes) {
        stats_.droppedSlow++;
        logf("dropping a slow client: " + std::to_string(c->outBytes.load()) + " bytes queued, frame type " +
             std::to_string(type) + " of " + std::to_string(sz));
        c->unread = true;
        close(id);
        return false;
    }
    c->outBytes.fetch_add(sz);
    {
        std::lock_guard<std::mutex> g(c->mu);
        c->out.push_back(std::move(frame));
    }
    stats_.framesOut++;
    requestFlush(c);
    return true;
}

bool Server::sendTopic(ConnId id, const Bytes& body) {
    auto c = find(id);
    if (!c || c->closed || !c->topic.load(std::memory_order_acquire)) return false;
    uint32_t n = c->topicsPending.load();
    while (n && !c->topicsPending.compare_exchange_weak(n, n - 1)) {}
    Bytes frame;
    if (!appendFrame(frame, kMsgTopic, body)) return false;
    size_t sz = frame.size();
    if (c->outBytes.load() + sz > cfg_.maxOutBytes) {
        close(id);
        return false;
    }
    c->outBytes.fetch_add(sz);
    {
        std::lock_guard<std::mutex> g(c->mu);
        c->out.push_back(std::move(frame));
    }
    stats_.framesOut++;
    requestFlush(c);
    return true;
}

void Server::askRelogin(ConnId id) {
    // Marked ahead of the frame, so that no answer to it is taken for the old session's.
    if (auto c = find(id)) c->askedRelogin.store(true, std::memory_order_release);
    send(id, kMsgReboot, {});
}

void Server::close(ConnId id) {
    {
        std::lock_guard<std::mutex> g(reqMu_);
        closeReq_.push_back(id);
    }
    poller_->wake();
}

size_t Server::queuedBytes(ConnId id) const {
    auto c = find(id);
    return c ? c->outBytes.load() : 0;
}

// ---------------------------------------------------------------- IO thread

void Server::run() {
    PollEvent evs[64];
    auto lastSweep = Clock::now();
    while (!stop_) {
        int n = poller_->wait(evs, 64, 100);
        for (int i = 0; i < n; i++) {
            if (evs[i].token == kWakeToken) continue;
            if (evs[i].token == 1) {
                acceptAll();
                continue;
            }
            auto c = find(evs[i].token);
            if (c) onConnEvent(c, evs[i].flags);
        }
        // Game-thread requests and hub-worker results.
        std::vector<ConnId> fl, cl;
        std::vector<std::tuple<ConnId, uint32_t, CertResult>> cd;
        {
            std::lock_guard<std::mutex> g(reqMu_);
            fl.swap(flushReq_);
            cl.swap(closeReq_);
            cd.swap(certDone_);
        }
        for (ConnId id : fl)
            if (auto c = find(id)) {
                c->flushQueued = false;
                if (!c->closed) flush(c);
            }
        for (ConnId id : cl)
            if (auto c = find(id)) closeConn(c, "closed by server");
        for (auto& [id, gen, r] : cd)
            if (auto c = find(id); c && !c->closed && c->state == State::AwaitCert && c->certGen == gen)
                onCertDone(c, std::move(r));

        // Resume readers the game thread has caught up with.
        for (size_t i = 0; i < paused_.size();) {
            auto c = paused_[i];
            if (c->closed) {
                paused_.erase(paused_.begin() + i);
                continue;
            }
            if (c->credit->events.load() <= cfg_.maxPendingEvents / 2 &&
                c->credit->bytes.load() <= cfg_.maxPendingBytes / 2) {
                paused_.erase(paused_.begin() + i);
                c->paused = false;
                updateInterest(c);
                pumpFrames(c);
                continue;
            }
            i++;
        }

        auto now = Clock::now();
        if (now - lastSweep > std::chrono::milliseconds(200)) {
            lastSweep = now;
            std::vector<std::shared_ptr<Conn>> all, expired;
            {
                std::lock_guard<std::mutex> g(mu_);
                for (auto& kv : conns_) all.push_back(kv.second);
            }
            for (auto& c : all) {
                noteRelogin(c);
                if (c->state != State::Established && now > c->deadline) expired.push_back(c);
            }
            for (auto& c : expired) {
                if (c->state == State::AwaitCert) {
                    refuseCert(c, c->cert && c->cert->answered ? "the hub did not answer" : "no cert answer");
                    continue;
                }
                if (c->state == State::Topic) {
                    closeConn(c, "topic timeout");
                    continue;
                }
                if (c->state == State::AwaitRelogin) {
                    closeConn(c, "did not log in again");
                    continue;
                }
                stats_.handshakeFailed++;
                closeConn(c, "handshake timeout");
            }
        }
    }
    std::vector<std::shared_ptr<Conn>> all;
    {
        std::lock_guard<std::mutex> g(mu_);
        for (auto& kv : conns_) all.push_back(kv.second);
    }
    for (auto& c : all) {
        flush(c);  // a goodbye queued just before the stop
        closeConn(c, "server stopping");
    }
    if (listener_ != kBadSock) {
        poller_->remove(listener_);
        sock::closeSock(listener_);
        listener_ = kBadSock;
    }
}

void Server::acceptAll() {
    for (int i = 0; i < 64; i++) {
        std::string peer;
        SockHandle fd = sock::acceptNb(listener_, peer);
        if (fd == kBadSock) return;
        size_t count;
        {
            std::lock_guard<std::mutex> g(mu_);
            count = conns_.size();
        }
        if (count >= cfg_.maxConns) {
            sock::closeSock(fd);
            continue;
        }
        auto c = std::make_shared<Conn>();
        c->id = nextId_++;
        c->fd = fd;
        c->peer = peer;
        c->deadline = Clock::now() + std::chrono::milliseconds(cfg_.handshakeTimeoutMs);
        if (!poller_->add(fd, c->id, kReadable)) {
            sock::closeSock(fd);
            continue;
        }
        {
            std::lock_guard<std::mutex> g(mu_);
            conns_[c->id] = c;
        }
        stats_.accepted++;
    }
}

void Server::onConnEvent(const std::shared_ptr<Conn>& c, uint32_t flags) {
    if (flags & kWritable) flush(c);
    if (c->closed) return;
    if (flags & kReadable)
        onReadable(c);
    else if (flags & kHangup)
        closeConn(c, "hangup");
}

void Server::onReadable(const std::shared_ptr<Conn>& c) {
    uint8_t buf[65536];
    for (int round = 0; round < 4 && !c->closed && !c->paused; round++) {
        sock::Io st;
        size_t n = sock::recvNb(c->fd, buf, sizeof buf, st);
        if (st == sock::Io::WouldBlock) return;
        if (st == sock::Io::Closed) {
            closeConn(c, "peer closed");
            return;
        }
        if (st == sock::Io::Error) {
            closeConn(c, "recv error");
            return;
        }
        c->parser.feed(buf, n);
        pumpFrames(c);
    }
}

void Server::pumpFrames(const std::shared_ptr<Conn>& c) {
    Frame f;
    while (!c->closed) {
        if (c->state == State::Established &&
            (c->credit->events.load() > cfg_.maxPendingEvents || c->credit->bytes.load() > cfg_.maxPendingBytes)) {
            if (!c->paused) {
                c->paused = true;
                stats_.readPauses++;
                updateInterest(c);
                paused_.push_back(c);
            }
            return;
        }
        auto st = c->parser.next(f);
        if (st == FrameParser::Status::NeedMore) return;
        if (st == FrameParser::Status::Error) {
            stats_.framingErrors++;
            closeConn(c, "framing error");
            return;
        }
        noteRelogin(c);
        switch (c->state) {
            case State::AwaitHello: onHello(c, f); break;
            case State::AwaitLogin: onLogin(c, f); break;
            case State::AwaitCert: onCertFrame(c, f); break;
            case State::Established: onEstablishedFrame(c, f); break;
            case State::AwaitRelogin: onRelogin(c, f); break;
            case State::Topic: onTopicFrame(c, f); break;
        }
    }
}

void Server::queueBare(const std::shared_ptr<Conn>& c, uint16_t type, const Bytes& payload) {
    Bytes frame;
    appendFrame(frame, type, payload);
    c->outBytes.fetch_add(frame.size());
    c->staged.push_back(std::move(frame));  // IO thread only: straight to the staging queue
    flush(c);
}

void Server::onHello(const std::shared_ptr<Conn>& c, Frame& f) {
    if (f.type == kMsgConnect) {
        // An empty type-0 connect ping: acknowledge and keep waiting for the real 0x01. A peer that pings and does not
        // read the answers is not a client.
        if (c->outBytes.load() > kMaxHelloBacklog) {
            stats_.handshakeFailed++;
            c->unread = true;
            closeConn(c, "unread connect replies");
            return;
        }
        queueBare(c, kMsgConnect, Bytes{0, 0});
        return;
    }
    if (f.type == kMsgTopic) {
        c->state = State::Topic;
        c->topic.store(true, std::memory_order_release);
        onTopicFrame(c, f);
        return;
    }
    if (f.type != kMsgHandshake) {
        stats_.handshakeFailed++;
        closeConn(c, "expected handshake (0x01)");
        return;
    }
    ClientHandshake hs;
    if (!parseClientHandshakeLenient(f.payload, hs)) {
        stats_.handshakeFailed++;
        closeConn(c, "short handshake body");
        return;
    }
    replyHandshake(c, hs);
    c->parser.setMode(FrameParser::Mode::ClientSeq, cfg_.maxFrame);
}

void Server::replyHandshake(const std::shared_ptr<Conn>& c, const ClientHandshake& hs) {
    // Always advertise our own build (516), whatever the client offered; the client keys its parse
    // width on the server-advertised build. Out-of-range clients are admitted.
    c->hs = hs;
    c->base = hs.baseKey();
    c->cert.reset();  // a reboot relogin starts certification over
    bool strong = false;
    Bytes nonce = newNonce(&strong);
    queueBare(c, kMsgHandshake, encryptBody(buildHandshakeReply(nonce), c->base));
    c->key.store(loginKey(c->base, nonce));
    c->nonce = strong ? std::move(nonce) : Bytes();
    c->state = State::AwaitLogin;
}

void Server::noteRelogin(const std::shared_ptr<Conn>& c) {
    if (c->state != State::Established || !c->askedRelogin.exchange(false, std::memory_order_acq_rel)) return;
    c->state = State::AwaitRelogin;
    c->deadline = Clock::now() + std::chrono::milliseconds(cfg_.reloginTimeoutMs);
}

// After a reboot the client's handshake comes enciphered under the old key and without the sequence seed, as its frame
// sequence goes on. Everything else it had under way was for the world that is gone.
void Server::onRelogin(const std::shared_ptr<Conn>& c, const Frame& f) {
    Bytes plain;
    bool ok = false;
    ClientHandshake hs;
    if (f.type != kMsgHandshake) return;
    if (!decryptBody(f.payload, c->key.load(), plain, ok) || !ok || !parseRelogHandshake(plain, hs)) {
        closeConn(c, "bad handshake after a reboot");
        return;
    }
    c->established.store(false);
    c->deadline = Clock::now() + std::chrono::milliseconds(cfg_.handshakeTimeoutMs);
    replyHandshake(c, hs);
}

std::string Server::guestCkeyFor(const LoginBlob& b) {
    if (!cfg_.guestCkey.empty()) return cfg_.guestCkey;
    uint32_t id;
    if (b.stableId(id)) return "Guest-" + std::to_string(id);
    return "Guest-" + std::to_string(++guestSeq_);
}

static bool isLoopbackPeer(const std::string& peer) {
    const size_t colon = peer.rfind(':');
    return (colon == std::string::npos ? peer : peer.substr(0, colon)) == "127.0.0.1";
}

// The bare IP of a "ip:port" peer, brackets stripped, as the hub expects it in 0x0048.
static std::string certPeerHost(const std::string& peer) {
    std::string h = peer;
    const size_t colon = h.rfind(':');
    if (colon != std::string::npos) h = h.substr(0, colon);
    if (h.size() >= 2 && h.front() == '[' && h.back() == ']') h = h.substr(1, h.size() - 2);
    return h;
}

// What the hub vouched for: the key and the machine it was asked about.
static std::string certIdentity(const LoginBlob& b) { return b.accountKey + '|' + b.machine; }

void Server::onLogin(const std::shared_ptr<Conn>& c, Frame& f) {
    uint32_t key = c->key.load();
    auto nextGuest = [&] { return cfg_.guestCkey.empty() ? "Guest-" + std::to_string(++guestSeq_) : cfg_.guestCkey; };
    if (f.type != kMsgWorldLogin) {
        // Not a login frame: a partial driver. Treat as a guest and keep the frame for the dispatch path.
        logf("login: first frame type " + std::to_string(f.type) + " is not 0x1a; minting guest");
        establish(c, nextGuest(), true);
        onEstablishedFrame(c, f);
        return;
    }
    LoginBlob blob;
    if (!parseLoginBlob(f.payload, key, blob)) {
        logf("login: 0x1a blob rejected; minting guest");
        establish(c, nextGuest(), true);
        return;
    }
    if (isLinkedLogin(blob.credential)) {
        onLinkedLogin(c, blob);
        return;
    }
    if (blob.guestShaped) {
        establish(c, guestCkeyFor(blob), true, blob.computerId());
        return;
    }
    if (blob.accountParsed && !accountKeyOk(blob.accountKey)) {
        refuseLogin(c, 6, "a key no account can have");
        return;
    }
    const bool named = blob.accountParsed && blob.accountKey.find('@') == std::string::npos;
    // No verifier:, trust the asserted account key for a 127.0.0.1 peer.
    if (named && isLoopbackPeer(c->peer)) {
        logf("login: loopback account " + ckey(blob.accountKey));
        establish(c, blob.accountKey, false, blob.computerId());
        return;
    }
    // A remote account login is certified by the hub: challenge it, then relay the token it answers with. Only a hub
    // certificate lets it in under the asserted name.
    if (certifier_) {
        if (!named || blob.machine.empty())
            refuseCert(c, "nothing the hub could certify [" + blob.fingerprint() + "]");
        else if (c->certifiedAs == certIdentity(blob)) {
            // Back after a restart, on the connection the hub certified: its handshake came under the certified key.
            logf("login: " + ckey(blob.accountKey) + " is still certified");
            establish(c, blob.accountKey, false, blob.computerId());
        } else
            challengeCert(c, std::move(blob));
        return;
    }
    logf("login: account not verified; guest [" + blob.fingerprint() + "]");
    establish(c, guestCkeyFor(blob), true, blob.computerId());
}

void Server::challengeCert(const std::shared_ptr<Conn>& c, LoginBlob blob) {
    const Bytes flag{0};
    queueBare(c, 0x001c, encryptBody(flag.data(), flag.size(), c->key.load()));
    c->state = State::AwaitCert;
    c->deadline = Clock::now() + std::chrono::milliseconds(cfg_.certTimeoutMs);
    ++c->certGen;
    c->cert = std::make_unique<Conn::PendingCert>();
    c->cert->blob = std::move(blob);
    logf("login: " + ckey(c->cert->blob.accountKey) + " challenged for hub certification");
}

void Server::onCertFrame(const std::shared_ptr<Conn>& c, const Frame& f) {
    if (!c->cert) {
        closeConn(c, "cert state lost");
        return;
    }
    if (f.type == 0x0036) {
        if (c->cert->answered) {
            refuseCert(c, "duplicate cert answer");
            return;
        }
        Bytes plain;
        bool ok = false;
        if (!decryptBody(f.payload, c->key.load(), plain, ok) || !ok || plain.size() != 5 || plain[0] != 0) {
            refuseCert(c, "malformed cert answer");
            return;
        }
        c->cert->answered = true;
        c->deadline = Clock::now() + std::chrono::milliseconds(cfg_.certWaitMs);
        CertQuery q;
        q.cauthKey = c->cert->blob.cauthKey;
        q.token = get32le(plain.data() + 1);
        q.ckey = ckey(c->cert->blob.accountKey);
        q.address = certPeerHost(c->peer);
        q.machine = c->cert->blob.machine;
        if (!certifier_ || !certifier_->submit(c->id, c->certGen, std::move(q), cfg_.certWaitMs))
            refuseCert(c, "too many are being certified");
        return;
    }
    // Anything before the answer is held, bounded, and replayed once the player is admitted.
    if (c->cert->held.size() >= 64 || c->cert->heldBytes + f.payload.size() > (64u << 10)) {
        closeConn(c, "too many frames before certification");
        return;
    }
    c->cert->heldBytes += f.payload.size();
    c->cert->held.push_back(f);
}

void Server::onCertDone(const std::shared_ptr<Conn>& c, CertResult r) {
    if (!c->cert) return;
    if (r.verdict != CertVerdict::Certified) {
        refuseCert(c, r.why.empty() ? "not certified" : r.why);
        return;
    }
    // Order matters: the empty 0x0036 ack goes out under the OLD key, then both sides re-key.
    const uint32_t kOld = c->key.load();
    const Bytes empty;
    queueBare(c, 0x0036, encryptBody(empty.data(), empty.size(), kOld));
    if (c->closed) return;
    c->key.store(rekeyedLoginKey(r.certStr, kOld));
    const std::string name = c->cert->blob.accountKey;
    const uint32_t cid = c->cert->blob.computerId();
    c->certifiedAs = certIdentity(c->cert->blob);
    std::vector<Frame> held = std::move(c->cert->held);
    c->cert.reset();
    logf("login: " + ckey(name) + " certified by hub");
    establish(c, name, false, cid);
    for (auto& hf : held) {  // held frames arrived under the old key
        Bytes plain;
        bool ok = false;
        if (!decryptBody(hf.payload, kOld, plain, ok) || !ok) continue;
        Event e;
        e.kind = Event::Kind::Frame;
        e.id = c->id;
        e.type = hf.type;
        e.body = std::move(plain);
        stats_.framesIn++;
        push(std::move(e));
    }
}

void Server::refuseLogin(const std::shared_ptr<Conn>& c, uint8_t reason, const std::string& why) {
    stats_.handshakeFailed++;
    queueBare(c, kMsgConnect, encryptBody({reason, 0}, c->key.load()));
    closeConn(c, "login refused: " + why);
}

void Server::refuseCert(const std::shared_ptr<Conn>& c, const std::string& why) {
    const std::string who = c->cert ? ckey(c->cert->blob.accountKey) + " " : std::string();
    c->cert.reset();
    refuseLogin(c, 9, who + "not certified: " + why);
}

// A login that claims to come over the trusted link and cannot prove it is no guest either: its player would come in
// under the address of whoever sent it.
void Server::onLinkedLogin(const std::shared_ptr<Conn>& c, const LoginBlob& blob) {
    LinkedLogin who;
    const Bytes nonce = std::exchange(c->nonce, {});
    std::string why =
        nonce.empty() ? "no nonce to prove it for" : readLinkedLogin(cfg_.linkSecret, nonce, blob.credential, who);
    const std::string address = why.empty() ? platform::plainAddress(who.address) : std::string();
    const LoginBlob guest = loginBlob(std::move(who.guest));
    if (why.empty() && address.empty()) why = "no address of the player";
    if (why.empty() && who.name.empty() && !guest.guestShaped) why = "neither a name nor a guest";
    if (why.empty()) {
        if (who.name.empty())
            establish(c, guestCkeyFor(guest), true, guest.computerId(), address);
        else {
            if (cfg_.onLinked) cfg_.onLinked(who.name, who.createdDay);
            establish(c, who.name, false, who.computerId, address);
        }
        return;
    }
    logf("refusing a login over the trusted link from " + c->peer + ": " + why);
    stats_.handshakeFailed++;
    const std::string say = "This server does not accept logins from this bridge. Its log says why.";
    Bytes text(say.begin(), say.end());
    text.push_back(0);
    queueBare(c, kMsgHostMessage, encryptBody(text, c->key.load()));
    if (!c->closed) queueBare(c, kMsgConnect, encryptBody({10, 0}, c->key.load()));  // access denied
    closeConn(c, "login over the trusted link refused");
}

void Server::establish(const std::shared_ptr<Conn>& c, const std::string& ckey, bool guest, uint32_t computerId,
                       const std::string& address) {
    c->state = State::Established;
    c->established.store(true, std::memory_order_release);
    stats_.established++;
    Event e;
    e.kind = Event::Kind::Connected;
    e.id = c->id;
    e.ckey = ckey;
    e.peer = c->peer;
    e.address = address;
    e.guest = guest;
    e.computerId = computerId;
    e.handshake = c->hs;
    e.key = c->key.load();
    push(std::move(e));
}

void Server::onEstablishedFrame(const std::shared_ptr<Conn>& c, const Frame& f) {
    Bytes plain;
    bool ok = false;
    if (!decryptBody(f.payload, c->key.load(), plain, ok) || !ok) {
        stats_.badChecksum++;
        return;
    }
    stats_.framesIn++;
    Event e;
    e.kind = Event::Kind::Frame;
    e.id = c->id;
    e.type = f.type;
    e.body = std::move(plain);
    e.credit = c->credit;
    c->credit->events.fetch_add(1);
    c->credit->bytes.fetch_add(e.body.size());
    push(std::move(e));
}

// Payload: five header bytes (byte 0 a flag word, bytes 1-4 a little-endian u32), then the query text up to its NUL.
void Server::onTopicFrame(const std::shared_ptr<Conn>& c, const Frame& f) {
    if (f.type != kMsgTopic) {
        closeConn(c, "unexpected frame on a topic connection");
        return;
    }
    if (c->topicsPending.fetch_add(1) >= cfg_.maxTopicsPending) {
        closeConn(c, "too many unanswered topics");
        return;
    }
    c->deadline = Clock::now() + std::chrono::milliseconds(cfg_.topicIdleMs);
    Event e;
    e.kind = Event::Kind::Topic;
    e.id = c->id;
    e.peer = c->peer;
    const Bytes& p = f.payload;
    if (p.size() >= 5) {
        e.topicFlags = p[0];
        e.topicAddr = uint32_t(p[1]) | uint32_t(p[2]) << 8 | uint32_t(p[3]) << 16 | uint32_t(p[4]) << 24;
    }
    size_t at = std::min<size_t>(5, p.size());
    size_t end = at;
    while (end < p.size() && p[end]) end++;
    if (end < p.size()) e.query.assign(p.begin() + at, p.begin() + end);
    stats_.framesIn++;
    push(std::move(e));
}

void Server::flush(const std::shared_ptr<Conn>& c) {
    while (!c->closed) {
        if (c->staged.empty()) {
            std::lock_guard<std::mutex> g(c->mu);
            c->staged.swap(c->out);
            c->stagedOff = 0;
        }
        if (c->staged.empty()) break;
        sock::ConstBuf bufs[16];
        int cnt = 0;
        size_t off = c->stagedOff;
        for (auto it = c->staged.begin(); it != c->staged.end() && cnt < 16; ++it, ++cnt) {
            bufs[cnt] = {it->data() + off, it->size() - off};
            off = 0;
        }
        sock::Io st;
        size_t n = sock::sendvNb(c->fd, bufs, cnt, st);
        if (st == sock::Io::WouldBlock) break;
        if (st != sock::Io::Ok) {
            closeConn(c, "send error");
            return;
        }
        stats_.bytesOut += n;
        c->outBytes.fetch_sub(n);
        while (n > 0 && !c->staged.empty()) {
            size_t avail = c->staged.front().size() - c->stagedOff;
            if (n >= avail) {
                n -= avail;
                c->staged.pop_front();
                c->stagedOff = 0;
            } else {
                c->stagedOff += n;
                n = 0;
            }
        }
    }
    bool want = !c->closed && (!c->staged.empty() || c->outBytes.load() > 0);
    if (want != c->wantOut) {
        c->wantOut = want;
        updateInterest(c);
    }
}

void Server::updateInterest(const std::shared_ptr<Conn>& c) {
    if (c->closed) return;
    uint32_t want = (c->paused ? 0u : uint32_t(kReadable)) | (c->wantOut ? uint32_t(kWritable) : 0u);
    if (want == c->interest) return;
    c->interest = want;
    poller_->modify(c->fd, c->id, want);
}

void Server::closeConn(const std::shared_ptr<Conn>& c, const std::string& reason) {
    if (c->closed.exchange(true)) return;
    poller_->remove(c->fd);
    if (c->unread)
        sock::abortSock(c->fd);
    else
        sock::closeSock(c->fd);
    c->fd = kBadSock;
    bool wasEstablished = c->established.load();
    {
        std::lock_guard<std::mutex> g(mu_);
        conns_.erase(c->id);
    }
    if (wasEstablished) {
        Event e;
        e.kind = Event::Kind::Disconnected;
        e.id = c->id;
        e.reason = reason;
        push(std::move(e));
    }
    logf("conn " + std::to_string(c->id) + " " + c->peer + " closed: " + reason);
}

}  // namespace within::net
