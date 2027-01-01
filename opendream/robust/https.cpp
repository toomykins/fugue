#include "https.h"
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <fcntl.h>
#include <memory>
#include <netdb.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <stdexcept>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

namespace robust {
namespace {

constexpr int kTimeoutMs = 10000;  // without any progress

using Clock = std::chrono::steady_clock;

struct Line {
    int fd = -1;
    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> context{nullptr, SSL_CTX_free};
    std::unique_ptr<SSL, decltype(&SSL_free)> ssl{nullptr, SSL_free};
    std::string who;
    Clock::time_point end = Clock::now() + std::chrono::seconds(60);  // of all of it

    Line() = default;
    Line(const Line&) = delete;
    ~Line() {
        ssl.reset();
        if (fd >= 0) close(fd);
    }

    bool ready(short events) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - Clock::now()).count();
        pollfd p{fd, events, 0};
        return left > 0 && poll(&p, 1, int(std::min<long long>(left, kTimeoutMs))) > 0;
    }

    void connect(const std::string& host, const std::string& port) {
        who = host;
        addrinfo hints{}, *found = nullptr;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host.c_str(), port.c_str(), &hints, &found)) throw std::runtime_error("cannot find " + host);
        std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> all(found, freeaddrinfo);
        for (addrinfo* a = found; a; a = a->ai_next) {
            fd = socket(a->ai_family, a->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, a->ai_protocol);
            if (fd < 0) continue;
            int error = 0;
            socklen_t size = sizeof error;
            if (::connect(fd, a->ai_addr, a->ai_addrlen) == 0) return;
            if (errno == EINPROGRESS && ready(POLLOUT) && !getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) &&
                !error)
                return;
            close(fd);
            fd = -1;
        }
        throw std::runtime_error("cannot reach " + host);
    }

    // Runs an operation of OpenSSL until it is done. 0: the other side has ended the connection.
    template <class F>
    size_t secure(F f) {
        while (true) {
            ERR_clear_error();
            const int n = f();
            if (n > 0) return size_t(n);
            switch (SSL_get_error(ssl.get(), n)) {
                case SSL_ERROR_WANT_READ:
                    if (!ready(POLLIN)) throw std::runtime_error(who + " does not answer");
                    break;
                case SSL_ERROR_WANT_WRITE:
                    if (!ready(POLLOUT)) throw std::runtime_error(who + " does not answer");
                    break;
                case SSL_ERROR_ZERO_RETURN: return 0;
                default: {
                    if (const long v = SSL_get_verify_result(ssl.get()); v != X509_V_OK)
                        throw std::runtime_error("the certificate is not good of " + who + ": " +
                                                 X509_verify_cert_error_string(v));
                    throw std::runtime_error("the secure connection to " + who + " failed");
                }
            }
        }
    }

    void secure(const std::string& host) {
        context.reset(SSL_CTX_new(TLS_client_method()));
        if (!context || !SSL_CTX_set_min_proto_version(context.get(), TLS1_2_VERSION) ||
            !SSL_CTX_set_default_verify_paths(context.get()))
            throw std::runtime_error("cannot set up a secure connection");
        SSL_CTX_set_verify(context.get(), SSL_VERIFY_PEER, nullptr);
        ssl.reset(SSL_new(context.get()));
        if (!ssl || !SSL_set_tlsext_host_name(ssl.get(), host.c_str()) || !SSL_set1_host(ssl.get(), host.c_str()) ||
            !SSL_set_fd(ssl.get(), fd))
            throw std::runtime_error("cannot set up a secure connection");
        secure([&] { return SSL_connect(ssl.get()); });
    }

    void write(const std::string& s) {
        for (size_t at = 0; at < s.size();) {
            if (ssl) {
                at += secure([&] { return SSL_write(ssl.get(), s.data() + at, int(s.size() - at)); });
                continue;
            }
            const ssize_t n = ::send(fd, s.data() + at, s.size() - at, MSG_NOSIGNAL);
            if (n > 0)
                at += size_t(n);
            else if (errno != EAGAIN || !ready(POLLOUT))
                throw std::runtime_error(who + " does not answer");
        }
    }

    size_t read(char* to, size_t size) {
        if (ssl) return secure([&] { return SSL_read(ssl.get(), to, int(size)); });
        while (true) {
            const ssize_t n = recv(fd, to, size, 0);
            if (n >= 0) return size_t(n);
            if (errno != EAGAIN || !ready(POLLIN)) throw std::runtime_error(who + " does not answer");
        }
    }
};

std::string header(const std::string& head, const std::string& name) {
    for (size_t at = head.find("\r\n"); at != std::string::npos; at = head.find("\r\n", at + 2)) {
        const char* line = head.c_str() + at + 2;
        if (strncasecmp(line, name.c_str(), name.size()) || line[name.size()] != ':') continue;
        size_t from = at + 3 + name.size();
        while (from < head.size() && head[from] == ' ') from++;
        return head.substr(from, head.find("\r\n", from) - from);
    }
    return "";
}

// Whether s holds the whole of a body in chunks; if so, it is put in out.
bool joinChunks(const std::string& s, size_t limit, std::string& out) {
    out.clear();
    for (size_t at = 0;;) {
        const size_t end = s.find("\r\n", at);
        if (end == std::string::npos) return false;
        size_t n = 0;
        if (std::from_chars(s.data() + at, s.data() + end, n, 16).ec != std::errc{} || n > limit)
            throw std::runtime_error("an answer that makes no sense");
        if (!n) return true;
        if (s.size() < end + 2 + n + 2) return false;
        out.append(s, end + 2, n);
        at = end + 2 + n + 2;
    }
}

}  // namespace

Answer fetch(const Request& r) {
    const std::string& url = r.url;
    const bool tls = url.starts_with("https://");
    if (!tls && !url.starts_with("http://")) throw std::runtime_error("not a web address: " + url);
    const size_t from = tls ? 8 : 7, slash = std::min(url.find('/', from), url.size());
    std::string host = url.substr(from, slash - from), port = tls ? "443" : "80";
    const std::string place = host, path = slash < url.size() ? url.substr(slash) : "/";
    if (const size_t colon = host.rfind(':'); colon != std::string::npos && host.find(']', colon) == std::string::npos)
        port = host.substr(colon + 1), host.resize(colon);
    if (host.size() > 2 && host[0] == '[') host = host.substr(1, host.size() - 2);
    if (url.find_first_of(" \r\n") != std::string::npos) throw std::runtime_error("not a web address: " + url);
    if (!tls && !r.plain && host != "127.0.0.1" && host != "localhost")
        throw std::runtime_error("the account service has to be reached over https");

    Line line;
    line.connect(host, port);
    if (tls) line.secure(host);
    std::string request = (r.type.empty() ? "GET " : "POST ") + path + " HTTP/1.1\r\nHost: " + place +
                          "\r\nConnection: close\r\nUser-Agent: Fugue\r\n" + r.headers;
    if (!r.type.empty())
        request += "Content-Type: " + r.type + "\r\nContent-Length: " + std::to_string(r.body.size()) + "\r\n";
    line.write(request + "\r\n" + r.body);

    std::string got;
    size_t body = std::string::npos;
    char buffer[8192];
    while (true) {
        if (body == std::string::npos) {
            if (const size_t end = got.find("\r\n\r\n"); end != std::string::npos) body = end + 4;
        }
        if (body != std::string::npos) {
            const std::string head = got.substr(0, body);
            Answer a;
            if (head.size() < 12 || !head.starts_with("HTTP/1.")) break;
            a.status = std::atoi(head.c_str() + 9);
            const std::string length = header(head, "Content-Length");
            if (!strcasecmp(header(head, "Transfer-Encoding").c_str(), "chunked")) {
                if (got.ends_with("\r\n\r\n") && joinChunks(got.substr(body), r.limit, a.body)) return a;
            } else if (!length.empty() || a.status == 204) {
                const size_t n = std::strtoull(length.c_str(), nullptr, 10);
                if (got.size() - body >= n) return a.body = got.substr(body, n), a;
            }
        }
        const size_t n = line.read(buffer, sizeof buffer);
        if (!n) {
            if (body == std::string::npos) break;
            const std::string head = got.substr(0, body);
            if (!header(head, "Content-Length").empty() || !header(head, "Transfer-Encoding").empty()) break;
            return {std::atoi(head.c_str() + 9), got.substr(body)};
        }
        got.append(buffer, n);
        if (got.size() > r.limit + 65536) break;
    }
    throw std::runtime_error(host + "'s answer makes no sense");
}

Answer post(const std::string& url, const std::string& json, const std::string& authorization) {
    Request r{.url = url, .body = json, .type = "application/json", .headers = "Accept: application/json\r\n"};
    if (!authorization.empty()) r.headers += "Authorization: " + authorization + "\r\n";
    return fetch(r);
}

}  // namespace robust
