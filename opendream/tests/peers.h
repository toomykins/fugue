// What robust/ speaks to, played on this machine: a web server, with a certificate of its own if asked, and the server's
// end of a Lidgren connection. Written after the protocols, not with robust/'s own code.
#pragma once
#include <arpa/inet.h>
#include <netinet/in.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cctype>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace peers {

// A socket on 127.0.0.1, on a port that was free
inline std::pair<int, int> listenHere(int type) {
    const int fd = socket(AF_INET, type | SOCK_CLOEXEC, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET, a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof a;
    if (fd < 0 || bind(fd, reinterpret_cast<sockaddr*>(&a), size) || (type == SOCK_STREAM && listen(fd, 16)) ||
        getsockname(fd, reinterpret_cast<sockaddr*>(&a), &size))
        throw std::runtime_error("no socket on 127.0.0.1");
    return {fd, ntohs(a.sin_port)};
}

struct Certificate {
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key{EVP_EC_gen("P-256"), EVP_PKEY_free};
    std::unique_ptr<X509, decltype(&X509_free)> own{X509_new(), X509_free};

    // Signed by itself, for that name; days: until it ends, negative for one that has ended
    explicit Certificate(const std::string& name, int days = 2) {
        X509* x = own.get();
        X509_set_version(x, 2);
        ASN1_INTEGER_set(X509_get_serialNumber(x), 1);
        X509_gmtime_adj(X509_getm_notBefore(x), -864000);
        X509_gmtime_adj(X509_getm_notAfter(x), 86400L * days);
        X509_set_pubkey(x, key.get());
        X509_NAME* who = X509_get_subject_name(x);
        X509_NAME_add_entry_by_txt(who, "CN", MBSTRING_ASC, reinterpret_cast<const uint8_t*>(name.c_str()), -1, -1, 0);
        X509_set_issuer_name(x, who);
        X509_EXTENSION* names = X509V3_EXT_conf_nid(nullptr, nullptr, NID_subject_alt_name, ("DNS:" + name).c_str());
        X509_add_ext(x, names, -1);
        X509_EXTENSION_free(names);
        if (!X509_sign(x, key.get(), EVP_sha256())) throw std::runtime_error("no certificate");
    }
    void save(const std::string& path) const {
        FILE* f = std::fopen(path.c_str(), "w");
        if (!f || !PEM_write_X509(f, own.get())) throw std::runtime_error("cannot write " + path);
        std::fclose(f);
    }
};

// Answers each connection once, with the bytes that answer makes of the request, and ends it.
class Web {
public:
    using Answer = std::function<std::string(const std::string& request)>;
    explicit Web(Answer answer, const Certificate* certificate = nullptr) : answer_(std::move(answer)) {
        std::tie(fd_, port_) = listenHere(SOCK_STREAM);
        if (certificate) {
            tls_.reset(SSL_CTX_new(TLS_server_method()));
            SSL_CTX_use_certificate(tls_.get(), certificate->own.get());
            SSL_CTX_use_PrivateKey(tls_.get(), certificate->key.get());
        }
        thread_ = std::thread([this] { serve(); });
    }
    ~Web() {
        stop_ = true;
        thread_.join();
        ::close(fd_);
    }
    int port() const { return port_; }
    std::string address(const std::string& scheme, const std::string& host = "127.0.0.1") const {
        return scheme + "://" + host + ":" + std::to_string(port_);
    }
    int connections() const { return connections_; }
    // What was asked since the last time
    std::vector<std::string> requests() {
        const std::lock_guard lock(mutex_);
        return std::exchange(requests_, {});
    }

private:
    void serve() {
        while (!stop_) {
            pollfd p{fd_, POLLIN, 0};
            if (poll(&p, 1, 20) <= 0) continue;
            const int fd = accept4(fd_, nullptr, nullptr, SOCK_CLOEXEC);
            if (fd < 0) continue;
            connections_++;
            const timeval wait{5, 0};
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
            std::unique_ptr<SSL, decltype(&SSL_free)> ssl(tls_ ? SSL_new(tls_.get()) : nullptr, SSL_free);
            if (!ssl || (SSL_set_fd(ssl.get(), fd) && SSL_accept(ssl.get()) == 1)) talk(fd, ssl.get());
            ::close(fd);
        }
    }
    void talk(int fd, SSL* ssl) {
        std::string got;
        char buffer[4096];
        auto whole = [&] {
            if (!got.empty() && !std::isupper(uint8_t(got[0]))) return true;  // no request
            const size_t end = got.find("\r\n\r\n"), length = got.find("Content-Length: ");
            return end != got.npos && (length > end || got.size() >= end + 4 + std::stoul(got.substr(length + 16)));
        };
        while (!whole()) {
            const ssize_t n = ssl ? SSL_read(ssl, buffer, sizeof buffer) : recv(fd, buffer, sizeof buffer, 0);
            if (n <= 0) return;
            got.append(buffer, size_t(n));
        }
        {
            const std::lock_guard lock(mutex_);
            requests_.push_back(got);
        }
        const std::string answer = answer_(got);
        for (size_t at = 0; at < answer.size();) {
            const ssize_t n = ssl ? SSL_write(ssl, answer.data() + at, int(answer.size() - at))
                                  : send(fd, answer.data() + at, answer.size() - at, MSG_NOSIGNAL);
            if (n <= 0) return;
            at += size_t(n);
        }
        if (ssl) SSL_shutdown(ssl);
        shutdown(fd, SHUT_WR);
        while (recv(fd, buffer, sizeof buffer, 0) > 0) {}
    }

    Answer answer_;
    int fd_ = -1, port_ = 0;
    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> tls_{nullptr, SSL_CTX_free};
    std::atomic<bool> stop_ = false;
    std::atomic<int> connections_ = 0;
    std::mutex mutex_;
    std::vector<std::string> requests_;
    std::thread thread_;
};

// One client's Lidgren server, which does only what it is told to.
class Lidgren {
public:
    enum : uint8_t { Ping = 129, Pong, Connect, ConnectResponse, Established, Acknowledge, Disconnect };
    static constexpr uint8_t kOrdered = 67, kUnordered = 34;
    struct Packet {
        uint8_t type = 0;
        int sequence = 0;
        bool fragment = false;
        std::string data;
        bool operator==(const Packet&) const = default;
    };

    Lidgren() { std::tie(fd_, port_) = listenHere(SOCK_DGRAM); }
    ~Lidgren() { ::close(fd_); }
    int port() const { return port_; }

    static std::string packed(const Packet& p) {
        const size_t bits = p.data.size() * 8;
        std::string s{char(p.type), char(p.sequence << 1 | int(p.fragment)), char(p.sequence >> 7), char(bits),
                      char(bits >> 8)};
        return s + p.data;
    }
    // A part of a message: the group, the whole's length in bits, the length of a part, and which one this is
    static Packet part(int sequence, int group, const std::string& whole, size_t size, size_t n) {
        std::string head;
        for (size_t v : {size_t(group), whole.size() * 8, size, n}) do
                head += char((v & 0x7F) | (v >= 0x80 ? 0x80 : 0));
            while (v >>= 7);
        return {kOrdered, sequence, true, head + whole.substr(n * size, size)};
    }
    static std::string text(const std::string& s) { return char(s.size()) + s; }

    void send(const std::string& datagram) {
        sendto(fd_, datagram.data(), datagram.size(), 0, reinterpret_cast<sockaddr*>(&client_), size_);
    }
    void send(const Packet& p) { send(packed(p)); }
    void acknowledge(const Packet& p) {
        send({Acknowledge, 0, false, {char(p.type), char(p.sequence), char(p.sequence >> 8)}});
    }
    // All that has arrived
    std::vector<Packet> receive() {
        std::vector<Packet> out;
        char d[65536];
        for (;;) {
            size_ = sizeof client_;
            const ssize_t n = recvfrom(fd_, d, sizeof d, MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&client_), &size_);
            if (n < 0) return out;
            for (size_t at = 0; at + 5 <= size_t(n);) {
                const auto byte = [&](size_t i) { return int(uint8_t(d[at + i])); };
                const size_t size = size_t((byte(3) | byte(4) << 8) + 7) / 8;
                if (at + 5 + size > size_t(n)) throw std::runtime_error("a packet longer than its datagram");
                out.push_back(
                    {uint8_t(byte(0)), byte(1) >> 1 | byte(2) << 7, (byte(1) & 1) != 0, std::string(d + at + 5, size)});
                at += 5 + size;
            }
        }
    }

private:
    int fd_ = -1, port_ = 0;
    sockaddr_in client_{};
    socklen_t size_ = sizeof client_;
};

}  // namespace peers
