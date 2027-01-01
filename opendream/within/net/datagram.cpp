#include "datagram.h"

namespace within::net {

Bytes DatagramHeader::encode() const {
    FieldWriter w;
    w.putInt32(fieldA);
    w.putInt32(fieldB);
    w.putByte(flags);
    if (flags == 0) w.putInt32(seq);
    return w.take();
}

bool decodeDatagramHeader(const Bytes& payload, DatagramHeader& h, size_t& consumed) {
    FieldReader r(payload);
    DatagramHeader o;
    if (!r.getInt32(o.fieldA) || !r.getInt32(o.fieldB) || !r.getByte(o.flags)) return false;
    if (o.flags == 0 && !r.getInt32(o.seq)) return false;
    h = o;
    consumed = payload.size() - r.remaining();
    return true;
}

}  // namespace within::net
