#include <arpa/inet.h>
#include <sys/random.h>
#include <cerrno>
#include "platform.h"

namespace within::net::platform {

bool randomBytes(uint8_t* p, size_t n) {
    while (n > 0) {
        ssize_t r = getrandom(p, n, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        p += r;
        n -= size_t(r);
    }
    return true;
}

std::string plainAddress(const std::string& address) {
    char out[INET6_ADDRSTRLEN];
    in_addr v4;
    in6_addr v6;
    if (inet_pton(AF_INET, address.c_str(), &v4) == 1) return inet_ntop(AF_INET, &v4, out, sizeof out);
    if (inet_pton(AF_INET6, address.c_str(), &v6) != 1) return {};
    if (IN6_IS_ADDR_V4MAPPED(&v6)) return inet_ntop(AF_INET, v6.s6_addr + 12, out, sizeof out);
    return inet_ntop(AF_INET6, &v6, out, sizeof out);
}

}  // namespace within::net::platform
