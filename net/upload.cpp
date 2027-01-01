#include "net/upload.h"
#include <algorithm>
#include <cctype>
#include <map>
#include "net/resource.h"
#include "proto/msg.h"

namespace fugue::net {
namespace {
Bytes head(uint32_t id) {
    Bytes b;
    putLe32(b, id);
    putLe32(b, 0xffffffff);
    return b;
}
uint32_t packets(size_t size) { return uint32_t((size + kUploadPacket - 1) / kUploadPacket); }
}  // namespace

uint8_t fileKindOf(const std::string& name) {
    static const std::map<std::string, uint8_t> kKinds = {
        {"mid", 1}, {"midi", 1}, {"mod", 1}, {"s3m", 1}, {"xm", 1},     {"it", 1},      {"wav", 2},   {"ogg", 2},
        {"mp3", 2}, {"dmi", 3},  {"bmp", 5}, {"png", 6}, {"jpg", 0x0b}, {"jpeg", 0x0b}, {"gif", 0x0d}};
    const size_t dot = name.rfind('.');
    if (dot == name.npos) return 0;
    std::string ext = name.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    const auto it = kKinds.find(ext);
    return it == kKinds.end() ? 0 : it->second;
}

void Uploads::add(const std::string& name, Bytes data, const List& list, Done done) {
    File f;
    f.id = resId(ByteSpan(data.data(), data.size()));
    const auto at = std::find_if(list.begin(), list.end(), [&](const auto& r) { return r.first == f.id; });
    if (at != list.end()) return done(uint32_t(at - list.begin()));
    f.name = name, f.data = std::move(data), f.done = std::move(done);
    files_.push_back(std::move(f));
    if (files_.size() == 1) offer();
}

void Uploads::offer() {
    const File& f = files_.front();
    Bytes b = head(f.id);
    putLe32(b, 0);
    putLe32(b, packets(f.data.size()) + 1);
    b.push_back(1);
    putLe32(b, uint32_t(f.data.size()));
    b.push_back(fileKindOf(f.name));
    b.insert(b.end(), f.name.begin(), f.name.end());
    b.insert(b.end(), 3, 0);
    send_(C2S::Upload, b);
}

void Uploads::onFrame(uint16_t type, ByteSpan b) {
    if (files_.empty()) return;
    File& f = files_.front();
    if (type == S2C::Upload) {
        if (b.size() < 13 || le32(&b[0]) != f.id || b[8] != 0) return;
        // Stock keeps one packet ahead of what it is asked for.
        const uint32_t last = std::min(packets(f.data.size()), std::min(le32(&b[9]), 0xfffffffeu) + 1);
        while (f.sent < last) {
            const size_t at = size_t(f.sent) * kUploadPacket, n = std::min(kUploadPacket, f.data.size() - at);
            Bytes d = head(f.id);
            putLe32(d, ++f.sent);
            putLe32(d, packets(f.data.size()) + 1);
            putLe32(d, uint32_t(at));
            d.insert(d.end(), f.data.begin() + long(at), f.data.begin() + long(at + n));
            if (!send_(C2S::Upload, d)) return;
        }
    } else if (type == S2C::UploadDone && b.size() >= 4) {
        const Done done = std::move(f.done);
        files_.pop_front();
        if (!files_.empty()) offer();
        done(le32(&b[0]));
    }
}

}  // namespace fugue::net
