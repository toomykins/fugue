#include "cipher.h"

namespace within::net {

Bytes encryptBody(const uint8_t* plain, size_t n, uint32_t key) {
    Bytes out(n + 1);
    uint8_t sum = 0;
    for (size_t i = 0; i < n; i++) {
        out[i] = uint8_t(plain[i] + sum + uint8_t(key >> (sum & 31)));
        sum = uint8_t(sum + plain[i]);
    }
    out[n] = sum;
    return out;
}

Bytes encryptBodyNoChecksum(const Bytes& plain, uint32_t key) {
    Bytes out(plain.size());
    uint8_t sum = 0;
    for (size_t i = 0; i < plain.size(); i++) {
        out[i] = uint8_t(plain[i] + sum + uint8_t(key >> (sum & 31)));
        sum = uint8_t(sum + plain[i]);
    }
    return out;
}

Bytes decryptBodyNoChecksum(const Bytes& c, uint32_t key) {
    Bytes out(c.size());
    uint8_t sum = 0;
    for (size_t i = 0; i < c.size(); i++) {
        out[i] = uint8_t(c[i] - sum - uint8_t(key >> (sum & 31)));
        sum = uint8_t(sum + out[i]);
    }
    return out;
}

bool decryptBody(const uint8_t* c, size_t len, uint32_t key, Bytes& plain, bool& ok) {
    plain.clear();
    ok = false;
    if (len == 0) return false;
    size_t n = len - 1;
    plain.resize(n);
    uint8_t sum = 0;
    for (size_t i = 0; i < n; i++) {
        plain[i] = uint8_t(c[i] - sum - uint8_t(key >> (sum & 31)));
        sum = uint8_t(sum + plain[i]);
    }
    ok = c[n] == sum;
    return true;
}

}  // namespace within::net
