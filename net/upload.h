// Files the player gives the world: an `as file`, `as icon` or `as sound` verb argument or input(). Both directions use
// message 0x0028, laid out like the 0x009f that brings files the other way:
//   c2s offer    [resID u32][ffffffff][0 u32][packets + 1 u32][01][size u32][kind u8][name\0][\0][0]
//   s2c request  [resID][ffffffff][00][packet u32]: from this packet on, or [resID][ffffffff][02]: refused
//   c2s data     [resID][ffffffff][packet u32][packets + 1 u32][offset u32][bytes]
//   s2c done     0x0029 [ordinal u32]: its place in the ResourceList, 0xffff when refused
// Only then does the client answer the input() or run the verb, naming the file by that place. A file that is in the
// ResourceList already is not sent. An empty file has no packets and is never requested.
#pragma once
#include <deque>
#include <functional>
#include <string>
#include <utility>
#include <vector>
#include "net/bytes.h"

namespace fugue::net {

constexpr uint8_t kFileValueKind = 5;  // a ResourceList place, as a verb's argument or an input()'s answer
constexpr uint32_t kNoFile = 0xffff;
constexpr size_t kUploadPacket = 0x7fe00;

// The resource class DreamSeeker states for a file, by its extension.
uint8_t fileKindOf(const std::string& name);

class Uploads {
public:
    using Send = std::function<bool(uint16_t type, const Bytes& body)>;
    using Done = std::function<void(uint32_t ordinal)>;  // kNoFile: refused
    using List = std::vector<std::pair<uint32_t, uint8_t>>;
    explicit Uploads(Send send) : send_(std::move(send)) {}
    // One file travels at a time, since 0x0029 does not say which it is for. `list` is the ResourceList.
    void add(const std::string& name, Bytes data, const List& list, Done done);
    void onFrame(uint16_t type, ByteSpan body);
    bool busy() const { return !files_.empty(); }

private:
    struct File {
        uint32_t id = 0;
        std::string name;
        Bytes data;
        Done done;
        uint32_t sent = 0;  // packets
    };
    void offer();
    Send send_;
    std::deque<File> files_;
};

}  // namespace fugue::net
