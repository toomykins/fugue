#include "resource_msgs.h"

namespace within::proto {

uint32_t resourcePacketTotal(size_t size) {
    if (size == 0) return 1;
    return uint32_t(1 + (size + kMaxResourcePacketData - 1) / kMaxResourcePacketData);
}

Bytes resourceOfferBody(uint32_t resId, uint32_t kind, std::string_view name, size_t size) {
    Bytes b;
    put32(b, resId);
    for (int i = 0; i < 4; i++) b.push_back(0xff);
    put32(b, 0);
    put32(b, resourcePacketTotal(size));
    b.push_back(0x01);
    put32(b, uint32_t(size));
    b.push_back(uint8_t(kind) | 0x80);
    putStr(b, name);
    putStr(b, "##action=load_rsc");
    b.push_back(0x00);  // uncompressed offer
    return b;
}

bool decodeResourceOffer(const Bytes& b, ResourceOffer& o) {
    if (b.size() < 23 || le32(&b[8]) != 0) return false;
    o.resId = le32(&b[0]);
    o.middle = le32(&b[4]);
    o.packetTotal = le32(&b[12]);
    o.found = b[16];
    o.size = le32(&b[17]);
    o.kindByte = b[21];
    size_t p = 22, n;
    o.name = cstr(b.data() + p, b.size() - p, n);
    if (p + n > b.size() || b[p + n - 1] != 0) return false;
    p += n;
    o.params = cstr(b.data() + p, b.size() - p, n);
    if (p + n > b.size() || b[p + n - 1] != 0) return false;
    p += n;
    o.compressed = false;
    o.wireLength = 0;
    if (p == b.size())
        return true;  // the trailer byte is optional on the wire (the client reads it only if bytes remain)
    if (b[p] == 0) return p + 1 == b.size();
    if (p + 5 != b.size()) return false;
    o.compressed = true;
    o.wireLength = le32(&b[p + 1]);
    return true;
}

Bytes encodeResourceOffer(const ResourceOffer& o) {
    Bytes b;
    put32(b, o.resId);
    put32(b, o.middle);
    put32(b, 0);
    put32(b, o.packetTotal);
    b.push_back(o.found);
    put32(b, o.size);
    b.push_back(o.kindByte);
    putStr(b, o.name);
    putStr(b, o.params);
    if (o.compressed) {
        b.push_back(1);
        put32(b, o.wireLength);
    } else
        b.push_back(0);
    return b;
}

Bytes resourceDataBody(uint32_t resId, uint32_t packetNum, uint32_t total, uint32_t offset, const uint8_t* chunk,
                       size_t n) {
    Bytes b;
    b.reserve(kResourceDataHeaderLen + n);
    put32(b, resId);
    for (int i = 0; i < 4; i++) b.push_back(0xff);
    put32(b, packetNum);
    put32(b, total);
    put32(b, offset);
    b.insert(b.end(), chunk, chunk + n);
    return b;
}

std::vector<Bytes> resourceDataBodies(uint32_t resId, uint32_t nextPacket, const Bytes& wire) {
    std::vector<Bytes> out;
    uint32_t total = resourcePacketTotal(wire.size());
    uint32_t first = nextPacket > 1 ? nextPacket : 1;
    size_t start = size_t(first - 1) * kMaxResourcePacketData;
    if (start > wire.size()) start = wire.size();
    for (size_t off = start, pkt = first;; off += kMaxResourcePacketData, pkt++) {
        size_t end = off + kMaxResourcePacketData;
        if (end > wire.size()) end = wire.size();
        out.push_back(resourceDataBody(resId, uint32_t(pkt), total, uint32_t(off), wire.data() + off, end - off));
        if (end >= wire.size()) break;
    }
    return out;
}

}  // namespace within::proto
