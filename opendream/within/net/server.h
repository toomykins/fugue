// Threading: one IO thread owns every socket. The game thread (the tick loop) only calls poll(), send() and close();
// none of them touches a socket or waits on one. A client that cannot keep up costs the game thread nothing but a
// bounded queue append, and is dropped when its queue passes maxOutBytes.
//
// Event order per connection is Connected, Frame*, Disconnected. Frame bodies are the deciphered, checksum-verified
// plaintext; a frame whose checksum fails is dropped and counted.
#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "frame.h"
#include "hublink.h"
#include "login.h"
#include "transport.h"

namespace within::net {

struct ServerConfig {
    std::string bindAddr;  // empty = any
    uint16_t port = 0;     // 0 = pick one; read it back with Server::port()
    int backlog = 128;
    size_t maxConns = 4096;
    size_t maxOutBytes = 8u << 20;      // unsent bytes a client may hold before it is dropped as too slow
    uint32_t maxPendingEvents = 4096;   // undelivered inbound frames per connection before reads pause
    size_t maxPendingBytes = 4u << 20;  // ... or undelivered inbound bytes, so 4096 frames of 64 KiB are not 256 MiB
    size_t maxFrame = 0xffff;           // the largest inbound frame; above 64 KiB it needs the 0xa0 escape
    int handshakeTimeoutMs = 10000;
    int reloginTimeoutMs = 900000;
    int topicIdleMs = 60000;         // a topic connection's life after its last query, answered or not
    uint32_t maxTopicsPending = 16;  // queries one topic connection may have unanswered before it is dropped
    std::string guestCkey;           // pins every guest identity (for tests)
    std::string linkSecret;          // what a trusted link proves to know (link.h); empty = none is believed
    std::string hubHost;
    uint16_t hubPort = 0;
    int certTimeoutMs = 30000;  // how long to wait for a challenged client's cert answer
    int certWaitMs = 60000;     // ... and then for the hub's verdict, its turn in the queue included
    int hubTimeoutMs = 10000;   // one exchange with the hub
    size_t certsPerAddress =
        16;  // questions to the hub for one address at a time, so that nobody fills the queue alone
    // Each player the link names, before they are in, and the day their account was made (link.h). From the IO thread.
    std::function<void(const std::string& key, uint32_t createdDay)> onLinked;
    std::function<void(const std::string&)> log;  // called from the IO thread
};

// What a connection holds that the game thread has not polled yet.
struct InboundCredit {
    std::atomic<uint32_t> events{0};
    std::atomic<uint64_t> bytes{0};
};

struct Event {
    enum class Kind { Connected, Frame, Disconnected, Topic } kind = Kind::Frame;
    ConnId id = 0;
    // Connected
    std::string ckey, peer;  // ckey carries the key as client.key spells it
    std::string address;     // the player's own, when a trusted link said so
    bool guest = false;
    uint32_t computerId = 0;
    ClientHandshake handshake;
    uint32_t key = 0;
    // Frame
    uint16_t type = 0;
    Bytes body;
    // Topic: a world-topic query from a connection that never logged in (reply with sendTopic)
    uint8_t topicFlags = 0;
    uint32_t topicAddr = 0;
    std::string query;
    // Disconnected
    std::string reason;
    std::shared_ptr<InboundCredit> credit;  // internal: inbound backpressure accounting
};

struct ServerStats {
    std::atomic<uint64_t> accepted{0}, established{0}, droppedSlow{0}, handshakeFailed{0}, badChecksum{0}, framesIn{0},
        framesOut{0}, bytesOut{0}, framingErrors{0}, readPauses{0};
};

class Server {
public:
    explicit Server(ServerConfig cfg);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    bool listen(std::string& err);  // binds; port() is valid afterwards
    uint16_t port() const { return port_; }
    void start();  // spawns the IO thread
    void stop();   // joins it and closes every socket

    // ---- game-thread API; never blocks on a socket ----
    size_t poll(std::vector<Event>& out);  // appends everything pending; returns the count
    // Enciphers plain under the connection's key and queues one frame. False if the connection is gone,
    // not yet established, the frame is oversize, or the client's queue is full (it is then dropped).
    bool send(ConnId id, uint16_t type, const Bytes& plain);
    // While it lives the frames sent do not wake the network thread one by one, but once, when it goes.
    class Batch {
    public:
        explicit Batch(Server* s) : s_(s) {
            if (s_) s_->batching_ = true;
        }
        ~Batch() {
            if (s_) s_->endBatch();
        }
        Batch(const Batch&) = delete;
        Batch& operator=(const Batch&) = delete;

    private:
        Server* s_;
    };
    // Answers one Topic event: queues the reply body as a bare (unenciphered) 0x0083 frame. False if the
    // connection is gone or its queue is full.
    bool sendTopic(ConnId id, const Bytes& body);
    // Tells the client the world reboots and has the connection wait for it to log in again: what it sends until then
    // is dropped, and its login arrives as a new Connected event with the same id.
    void askRelogin(ConnId id);
    void close(ConnId id);
    size_t queuedBytes(ConnId id) const;

    const ServerStats& stats() const { return stats_; }

private:
    struct Conn;
    enum class State { AwaitHello, AwaitLogin, AwaitCert, Established, AwaitRelogin, Topic };

    void run();
    void acceptAll();
    void onConnEvent(const std::shared_ptr<Conn>& c, uint32_t flags);
    void onReadable(const std::shared_ptr<Conn>& c);
    void pumpFrames(const std::shared_ptr<Conn>& c);
    void noteRelogin(const std::shared_ptr<Conn>& c);
    void onRelogin(const std::shared_ptr<Conn>& c, const Frame& f);
    void replyHandshake(const std::shared_ptr<Conn>& c, const ClientHandshake& hs);
    void onHello(const std::shared_ptr<Conn>& c, Frame& f);
    void onLogin(const std::shared_ptr<Conn>& c, Frame& f);
    void establish(const std::shared_ptr<Conn>& c, const std::string& ckey, bool guest, uint32_t computerId = 0,
                   const std::string& address = {});
    void onLinkedLogin(const std::shared_ptr<Conn>& c, const LoginBlob& blob);
    // Remote account certification against the hub: a non-loopback account login is challenged, its token relayed to
    // the hub, and the player admitted only on a hub certificate. One the hub does not vouch for is refused, not made
    // a guest.
    void challengeCert(const std::shared_ptr<Conn>& c, LoginBlob blob);
    void onCertFrame(const std::shared_ptr<Conn>& c, const Frame& f);
    void onCertDone(const std::shared_ptr<Conn>& c, CertResult r);
    void refuseLogin(const std::shared_ptr<Conn>& c, uint8_t reason, const std::string& why);
    void refuseCert(const std::shared_ptr<Conn>& c, const std::string& why);
    void onEstablishedFrame(const std::shared_ptr<Conn>& c, const Frame& f);
    void onTopicFrame(const std::shared_ptr<Conn>& c, const Frame& f);
    void flush(const std::shared_ptr<Conn>& c);
    void updateInterest(const std::shared_ptr<Conn>& c);
    void closeConn(const std::shared_ptr<Conn>& c, const std::string& reason);
    void queueBare(const std::shared_ptr<Conn>& c, uint16_t type, const Bytes& payload);
    void push(Event&& e);
    void requestFlush(const std::shared_ptr<Conn>& c);
    void endBatch();
    bool batching_ = false, wakeOwed_ = false;  // the game thread's
    std::shared_ptr<Conn> find(ConnId id) const;
    std::string guestCkeyFor(const LoginBlob& b);
    void logf(const std::string& s) {
        if (cfg_.log) cfg_.log(s);
    }

    ServerConfig cfg_;
    uint16_t port_ = 0;
    SockHandle listener_ = kBadSock;
    std::unique_ptr<Poller> poller_;
    std::thread io_;
    std::atomic<bool> stop_{false};

    mutable std::mutex mu_;  // conns_
    std::unordered_map<ConnId, std::shared_ptr<Conn>> conns_;
    std::atomic<ConnId> nextId_{2};              // 0 = wake, 1 = listener
    std::vector<std::shared_ptr<Conn>> paused_;  // IO thread only: readers waiting for the game thread

    std::mutex evMu_;
    std::vector<Event> events_;

    std::mutex reqMu_;
    std::vector<ConnId> flushReq_, closeReq_;
    std::vector<std::tuple<ConnId, uint32_t, CertResult>> certDone_;  // hub results, worker -> IO thread

    std::unique_ptr<HubCertifier> certifier_;  // null unless cfg_.hubHost is set

    std::atomic<uint64_t> guestSeq_{0};
    ServerStats stats_;
};

}  // namespace within::net
