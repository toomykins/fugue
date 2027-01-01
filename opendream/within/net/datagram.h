// Reliable-UDP sequencing header. The TCP path does not use it; a UDP
// transport would need it.
#pragma once
#include "bytes.h"

namespace within::net {

struct DatagramHeader {
    uint32_t fieldA = 0, fieldB = 0;
    uint8_t flags = 0;  // 0 == data-carrying: seq is present
    uint32_t seq = 0;
    Bytes encode() const;
};

// Returns false on truncation; consumed is the header length.
bool decodeDatagramHeader(const Bytes& payload, DatagramHeader& h, size_t& consumed);

}  // namespace within::net
