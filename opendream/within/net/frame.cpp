#include "frame.h"

namespace within::net {

bool appendFrame(Bytes& out, uint16_t type, const uint8_t* payload, size_t n) {
    if (n > kMaxExtPayload) return false;
    if (n > kMaxPayload) {
        put16be(out, kExtHeaderType);
        put16be(out, 6);
        put16be(out, type);
        out.push_back(uint8_t(n >> 24));
        out.push_back(uint8_t(n >> 16));
        out.push_back(uint8_t(n >> 8));
        out.push_back(uint8_t(n));
    } else {
        put16be(out, type);
        put16be(out, uint16_t(n));
    }
    out.insert(out.end(), payload, payload + n);
    return true;
}

FrameParser::Status FrameParser::next(Frame& out, uint16_t* seq) {
    const uint8_t* p = buf_.data() + off_;
    size_t avail = buf_.size() - off_;
    size_t hdr = 0, plen = 0;
    uint16_t type = 0, sq = 0;

    if (mode_ == Mode::ClientSeq) {
        if (avail < 6) return Status::NeedMore;
        sq = get16be(p);
        type = get16be(p + 2);
        plen = get16be(p + 4);
        hdr = 6;
    } else {
        if (avail < 4) return Status::NeedMore;
        type = get16be(p);
        plen = get16be(p + 2);
        hdr = 4;
    }
    // The reader branches on the type alone; the escape needs its six body bytes to exist.
    if (type == kExtHeaderType && plen >= 6) {
        if (avail < hdr + 6) return Status::NeedMore;
        p += hdr;
        type = get16be(p);
        const uint32_t n = uint32_t(p[2]) << 24 | uint32_t(p[3]) << 16 | uint32_t(p[4]) << 8 | p[5];
        if (n > kMaxExtPayload) return Status::Error;
        plen = n;
        p -= hdr;
        hdr += 6;
    }
    if (plen > max_) return Status::Error;
    if (avail < hdr + plen) return Status::NeedMore;

    out.type = type;
    out.payload.assign(p + hdr, p + hdr + plen);
    if (seq) *seq = sq;
    off_ += hdr + plen;
    if (off_ == buf_.size()) {
        buf_.clear();
        off_ = 0;
    } else if (off_ > (1u << 16)) {
        buf_.erase(buf_.begin(), buf_.begin() + off_);
        off_ = 0;
    }
    return Status::Ok;
}

}  // namespace within::net
