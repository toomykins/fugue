//   server -> client:  [type u16 BE][len u16 BE][payload]
//   client -> server:  [seq u16 BE][type u16 BE][len u16 BE][payload]   (after the handshake frame)
//
// A payload over 0xFFFF goes out behind the 0x00a0 escape:
//   [00a0][0006][realType u16 BE][realLen u32 BE] then realLen payload bytes.
// The parser is incremental so a nonblocking socket can feed it whatever recv() returned.
#pragma once
#include "bytes.h"

namespace within::net {

constexpr size_t kMaxPayload = 0xFFFF;
constexpr uint16_t kExtHeaderType = 0x00a0;
constexpr size_t kMaxExtPayload = 0xFFFFFF;

struct Frame {
    uint16_t type = 0;
    Bytes payload;
};

// Appends the wire bytes of one frame. False when the payload exceeds kMaxExtPayload.
bool appendFrame(Bytes& out, uint16_t type, const uint8_t* payload, size_t n);
inline bool appendFrame(Bytes& out, uint16_t type, const Bytes& p) {
    return appendFrame(out, type, p.data(), p.size());
}

class FrameParser {
public:
    enum class Mode { Plain, ClientSeq };  // Plain: s2c layout with the 0xa0 escape. ClientSeq: c2s layout.
    enum class Status { Ok, NeedMore, Error };

    // maxPayload bounds what one frame may claim; a larger claim is an Error, so a hostile peer cannot
    // make the parser buffer 16 MiB on its say-so.
    explicit FrameParser(Mode m = Mode::Plain, size_t maxPayload = kMaxExtPayload) : mode_(m), max_(maxPayload) {}

    // Switches layout mid-stream (after the handshake); bytes already buffered are read in the new layout.
    void setMode(Mode m, size_t maxPayload) {
        mode_ = m;
        max_ = maxPayload;
    }
    void feed(const uint8_t* p, size_t n) { buf_.insert(buf_.end(), p, p + n); }
    Status next(Frame& out, uint16_t* seq = nullptr);
    size_t buffered() const { return buf_.size() - off_; }

private:
    Mode mode_;
    size_t max_;
    Bytes buf_;
    size_t off_ = 0;
};

}  // namespace within::net
