// The 0x009f resource-transfer bodies: the offer, the data packets and their slicing. The payload
// cipher (net::encodeResource) lives in within/net; callers pass already-ciphered wire bytes.
#pragma once
#include "wire.h"

namespace within::proto {

constexpr size_t kMaxResourcePacketData = 0x7FE00;
constexpr size_t kResourceDataHeaderLen = 20;

// Packet 0 is the offer, then one packet per kMaxResourcePacketData chunk.
uint32_t resourcePacketTotal(size_t wireSize);
// [id][ff ff ff ff][pkt 0][total][01][size][kind|0x80][name\0]["##action=load_rsc"\0][00]
Bytes resourceOfferBody(uint32_t resId, uint32_t kind, std::string_view name, size_t size);
struct ResourceOffer {
    uint32_t resId = 0, middle = 0xffffffff, packetTotal = 0, size = 0;
    uint8_t found = 1, kindByte = 0;
    std::string name, params;
    bool compressed = false;
    uint32_t wireLength = 0;
};
bool decodeResourceOffer(const Bytes& body, ResourceOffer& out);
Bytes encodeResourceOffer(const ResourceOffer& o);
// [id][ff ff ff ff][pkt][total][offset] then the chunk verbatim.
Bytes resourceDataBody(uint32_t resId, uint32_t packetNum, uint32_t total, uint32_t offset, const uint8_t* chunk,
                       size_t n);
// Every data body from the client's packet cursor on (0 and 1 both mean the start). wire is the
// whole ciphered resource: the cipher is a stream seeded once per resource, so it is sliced, never re-run.
std::vector<Bytes> resourceDataBodies(uint32_t resId, uint32_t nextPacket, const Bytes& wire);

}  // namespace within::proto
