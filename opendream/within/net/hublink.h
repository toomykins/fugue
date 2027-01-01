// The pure wire functions are offline-testable. HubCertifier runs the blocking round trip on a small worker pool so the
// IO thread never waits on the hub; each result returns through a callback the caller marshals back to its own thread.
#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "bytes.h"

namespace within::net {

struct CertQuery {
    uint32_t cauthKey = 0, token = 0;
    std::string ckey, address, machine;
};
enum class CertVerdict { Certified, Refused, Unavailable };
struct CertResult {
    CertVerdict verdict = CertVerdict::Unavailable;
    std::string certStr;  // the hub's certificate, used for the re-key, only when Certified
    std::string why;      // human text for a refusal or failure; never a secret
};

// 0x0048 verify-member payload: the plaintext fields scrambled under the hub's 0x0042 nonce with the
// trailing sum byte. For an anonymous server world.hub is empty and the password field is md5("").
Bytes encodeCertQuery(const CertQuery& q, uint32_t nonce);
// Parses a 0x0043 reply payload: unscrambles under nonce, requires the sum to match, yields the
// signed code byte (as unsigned) and the NUL-free text. False on a bad sum or an empty payload.
bool decodeHubReply(const Bytes& payload, uint32_t nonce, uint8_t& code, std::string& text);
// The server-role port in a /HubPorts body (e.g. "6001\r\n20002\r\n" -> 20002); accepts a chunked
// HTTP reply. False if no second number is found.
bool parseHubPorts(const std::string& httpReply, uint16_t& serverPort);

// Who counts as one asker: an IPv4 address, or the /64 network of an IPv6 one.
std::string addressGroup(const std::string& address);

// One blocking certification against host:port, on a worker thread. timeoutMs bounds the connect and then the whole
// exchange. Touches no shared server state.
CertResult certifyOnce(const std::string& host, uint16_t port, const CertQuery& q, int timeoutMs,
                       const std::atomic<bool>& stop);

class HubCertifier {
public:
    using Done = std::function<void(ConnId, uint32_t gen, CertResult)>;
    HubCertifier(std::string host, uint16_t port, int timeoutMs, Done done, size_t perAddress = 16, int workers = 4);
    ~HubCertifier();
    HubCertifier(const HubCertifier&) = delete;
    HubCertifier& operator=(const HubCertifier&) = delete;

    // Never blocks; false if the queue is full, or as many as perAddress for the same address are not settled yet. One
    // that waited longer than maxWaitMs for a worker is not asked about.
    bool submit(ConnId id, uint32_t gen, CertQuery q, int maxWaitMs);

private:
    struct Job {
        ConnId id;
        uint32_t gen;
        CertQuery q;
        std::string from;     // addressGroup of the player
        long long expiresMs;  // steady clock
    };
    void workerLoop();
    uint16_t resolvePort();  // worker-side; caches the /HubPorts answer, falls back to 20002

    const std::string host_;
    const uint16_t cfgPort_;
    const int timeoutMs_;
    Done done_;

    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Job> queue_;
    std::map<std::string, size_t> asking_;  // by addressGroup, queued and under way
    const size_t perAddress_;
    std::atomic<bool> stop_{false};
    uint16_t resolvedPort_ = 0;  // under mu_
    bool portResolved_ = false;  // under mu_
    std::vector<std::thread> workers_;

    static constexpr size_t kMaxQueue = 512;  // everyone comes back at once when the server restarts
};

}  // namespace within::net
