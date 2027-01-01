#include "session.h"
#include <atomic>
#include <sodium.h>
#include <thread>
#include <utility>
#include <zlib.h>
#include <zstd.h>

namespace robust {
namespace {
constexpr size_t kMaxUnpacked = 256 << 20;
Reader reader(const std::string& s) { return {{reinterpret_cast<const uint8_t*>(s.data()), s.size()}}; }
}  // namespace

std::string inflateRaw(std::string_view data) {
    z_stream z{};
    if (inflateInit2(&z, -15) != Z_OK) throw std::runtime_error("zlib");
    z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
    z.avail_in = uInt(data.size());
    std::string out;
    char buffer[32768];
    int rc = Z_OK;
    while (rc == Z_OK && out.size() < kMaxUnpacked) {
        z.next_out = reinterpret_cast<Bytef*>(buffer);
        z.avail_out = sizeof buffer;
        rc = inflate(&z, Z_SYNC_FLUSH);
        out.append(buffer, sizeof buffer - z.avail_out);
    }
    inflateEnd(&z);
    // The server flushes the stream without ending it, so running out of input is the normal end.
    if (rc != Z_STREAM_END && rc != Z_BUF_ERROR) throw std::runtime_error("bad compressed data");
    return out;
}

std::string unzstd(std::string_view data, size_t limit) {
    std::unique_ptr<ZSTD_DStream, size_t (*)(ZSTD_DStream*)> z(ZSTD_createDStream(), ZSTD_freeDStream);
    std::string out, buffer(ZSTD_DStreamOutSize(), 0);
    ZSTD_inBuffer in{data.data(), data.size(), 0};
    for (;;) {
        ZSTD_outBuffer o{buffer.data(), buffer.size(), 0};
        size_t rc = ZSTD_decompressStream(z.get(), &o, &in);
        if (ZSTD_isError(rc)) throw std::runtime_error("bad compressed data");
        out.append(buffer, 0, o.pos);
        if (out.size() > limit) throw std::runtime_error("compressed data too large");
        if (rc == 0 || (in.pos == in.size && o.pos < buffer.size())) return out;
    }
}

Session::Session(Schema& schema, const std::string& host, int port, std::string user, Account account)
    : schema_(schema),
      net_(host, port),
      user_(account.name.empty() ? std::move(user) : account.name),
      account_(std::move(account)) {
    if (sodium_init() < 0) throw std::runtime_error("cannot set up encryption");
    net_.onMessage = [this](BitReader r, bool reliable) { receive(r, reliable); };
}

void Session::poll(int waitMs) {
    login();
    net_.poll(waitMs);
    login();
    sendProof();
    if (state_.empty()) return;
    const std::string s = std::exchange(state_, {});
    BitReader r(reinterpret_cast<const uint8_t*>(s.data()), s.size() * 8);
    handle("MsgState", r, false);
}

void Session::event(const Value& v) {
    if (!v) return;
    std::string s;
    schema_.writeObject(s, v);
    send("MsgEntity", BitWriter().u8(1).u32(tick_).u32(++sequence_).varI32(int32_t(s.size())).bytes(s),
         Delivery::ReliableOrdered);
}

void Session::login() {
    if (sentLogin_ || net_.state() != Connection::State::Connected) return;
    sentLogin_ = true;
    // name, has an account, needs the server's key, wants encryption (which only a login with an account sets up)
    net_.send(BitWriter().string(user_).boolean(bool(account_)).boolean(true).boolean(true), Delivery::ReliableOrdered);
}

struct Session::Joining {
    std::atomic<bool> done = false;
    std::string error;
    std::string proof;
};

// The server sent a challenge. Only the holder of its key can read the answer, which holds a new key for this connection;
// the account service is told a hash of both, and the server asks it whose they are.
void Session::prove(BitReader& r) {
    if (!account_ || joining_) return net_.close("Unexpected request to sign in");
    const std::string challenge = r.bytes(size_t(r.varI32())), serverKey = r.bytes(size_t(r.varI32()));
    if (serverKey.size() != crypto_box_PUBLICKEYBYTES) return net_.close("The server's key makes no sense");
    randombytes_buf(key_.data(), key_.size());
    const std::string key(key_.begin(), key_.end()), both = key + challenge;
    joining_ = std::make_shared<Joining>();
    joining_->proof.resize(both.size() + crypto_box_SEALBYTES);
    crypto_box_seal(reinterpret_cast<uint8_t*>(joining_->proof.data()), reinterpret_cast<const uint8_t*>(both.data()),
                    both.size(), reinterpret_cast<const uint8_t*>(serverKey.data()));
    const std::string mix = key + serverKey;
    uint8_t digest[crypto_hash_sha256_BYTES];
    crypto_hash_sha256(digest, reinterpret_cast<const uint8_t*>(mix.data()), mix.size());
    std::string hash(sodium_base64_encoded_len(sizeof digest, sodium_base64_VARIANT_ORIGINAL), 0);
    sodium_bin2base64(hash.data(), hash.size(), digest, sizeof digest, sodium_base64_VARIANT_ORIGINAL);
    hash.pop_back();
    // On its own thread, as the connection to the game must be kept alive meanwhile. It outlives this if need be.
    std::thread([j = joining_, a = account_, hash] {
        try {
            announce(a, hash);
        } catch (const std::exception& e) { j->error = e.what(); }
        j->done = true;
    }).detach();
}

void Session::sendProof() {
    if (!joining_ || !joining_->done || encrypted_) return;
    if (!joining_->error.empty()) return net_.close(joining_->error);
    std::string hex, id;
    for (char c : account_.id)
        if (c != '-') hex += c;
    if (hex.size() != 32) return net_.close("The account's id makes no sense");
    // A GUID's first three parts are numbers, sent lowest byte first.
    for (int i : {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15})
        id += char(std::strtoul(hex.substr(size_t(i) * 2, 2).c_str(), nullptr, 16));
    // The last is an id of this machine, which the player is not made to give.
    net_.send(BitWriter().bytes(id).varI32(int32_t(joining_->proof.size())).bytes(joining_->proof).varI32(0),
              Delivery::ReliableOrdered);
    encrypted_ = true;
}

bool Session::open(BitReader r) {
    if (r.left() / 8 < 8 + crypto_aead_xchacha20poly1305_ietf_ABYTES) return false;
    uint8_t nonce[crypto_aead_xchacha20poly1305_ietf_NPUBBYTES] = {};
    for (int i = 0; i < 8; i++) nonce[i] = r.u8();
    const std::string sealed = r.bytes(r.left() / 8);
    plain_.resize(sealed.size());
    unsigned long long size = 0;
    if (crypto_aead_xchacha20poly1305_ietf_decrypt(plain_.data(), &size, nullptr,
                                                   reinterpret_cast<const uint8_t*>(sealed.data()), sealed.size(),
                                                   nullptr, 0, nonce, key_.data()))
        return false;
    plain_.resize(size);
    return true;
}

void Session::transmit(BitWriter w, Delivery delivery) {
    if (encrypted_) {
        nonce_ += 2;  // the server's are even
        uint8_t nonce[crypto_aead_xchacha20poly1305_ietf_NPUBBYTES] = {};
        for (int i = 0; i < 8; i++) nonce[i] = uint8_t(nonce_ >> (8 * i));
        BitWriter sealed;
        sealed.u64(nonce_);
        sealed.data.resize(8 + w.data.size() + crypto_aead_xchacha20poly1305_ietf_ABYTES);
        crypto_aead_xchacha20poly1305_ietf_encrypt(sealed.data.data() + 8, nullptr, w.data.data(), w.data.size(),
                                                   nullptr, 0, nullptr, nonce, key_.data());
        sealed.bits = sealed.data.size() * 8;
        w = std::move(sealed);
    }
    net_.send(std::move(w), delivery);
}

void Session::send(const std::string& name, const BitWriter& body, Delivery delivery) {
    auto it = ids_.find(name);
    if (it == ids_.end()) return;
    BitWriter w;
    w.u8(uint8_t(it->second));
    w.data.insert(w.data.end(), body.data.begin(), body.data.end());
    w.bits += body.bits;
    transmit(std::move(w), delivery);
}

void Session::answerLogin(BitReader& r) {
    if (!encrypted_) {
        const bool in = r.boolean();
        r.pad();
        if (!in) return prove(r);
    }
    user_ = r.string();
    loggedIn_ = true;
}

void Session::receive(BitReader r, bool reliable) {
    if (encrypted_) {
        if (!open(r)) return net_.close("The connection's encryption failed");
        r = BitReader(plain_.data(), plain_.size() * 8);
    }
    if (!loggedIn_) {
        try {
            answerLogin(r);
        } catch (const std::exception&) { net_.close("Bad answer to the login"); }
        return;
    }
    int id = r.u8();
    auto it = names_.find(id);
    std::string name = it == names_.end() ? "#" + std::to_string(id) : it->second;
    if (name == "MsgState" && !reliable) {
        state_ = r.bytes(r.left() / 8);
        return;
    }
    handle(name, r, reliable);
}

void Session::handle(const std::string& name, BitReader& r, bool reliable) {
    try {
        dispatch(name, r, reliable);
    } catch (const std::exception& e) {
        if (onUnread) onUnread(name, e.what());
    }
}

void Session::dispatch(const std::string& name, BitReader& r, bool reliable) {
    if (name == "MsgStringTableEntries") {
        for (uint32_t n = r.u32(); n > 0; n--) {
            int id = r.varI32();
            std::string s = r.string();
            names_[id] = s;
            ids_[s] = id;
        }
    } else if (name == "MsgMapStrServerHandshake") {
        send("MsgMapStrClientHandshake", BitWriter().boolean(true), Delivery::ReliableOrdered);
    } else if (name == "MsgMapStrStrings") {
        int size = r.varI32();
        std::string table = unzstd(r.bytes(size_t(size)), kMaxUnpacked);
        Reader t = reader(table);
        schema_.strings.clear();
        for (uint64_t n = t.varint(); n > 0; n--) schema_.strings.emplace_back(t.take(t.varint()));
        send("MsgMapStrClientHandshake", BitWriter().boolean(false), Delivery::ReliableOrdered);
    } else if (name == "MsgTransferInit") {
        if (r.boolean()) throw std::runtime_error("the server wants its large files fetched over a web socket");
        send("MsgTransferAckInit", {}, Delivery::ReliableOrdered);
    } else if (name == "MsgState") {
        int plain = r.varI32(), packed = r.varI32();
        std::string s = r.bytes(size_t(packed > 0 ? packed : plain));
        if (packed > 0) s = unzstd(s, kMaxUnpacked);
        static const char kState[] = "Robust.Shared.GameStates.GameState";
        const Type* type = nullptr;
        for (uint32_t i = 1; (type = schema_.type(i)) && type->name != kState;) i++;
        if (!type) throw std::runtime_error("the server's library has no GameState");
        Reader t = reader(s);
        Value v = schema_.read(t, type);
        if (t.at != s.size())
            throw std::runtime_error("game state: " + std::to_string(s.size() - t.at) + " bytes left over");
        const uint32_t from = uint32_t(v["FromSequence"]["Value"].i), to = uint32_t(v["ToSequence"]["Value"].i);
        // A server that has only had forced states to send drops the ones in between as too big: it has lost count of what
        // we hold, as it does with who joins in its first ticks, and sends the whole map every time. Only this ends that.
        if (reliable && forced_ && from)
            send("MsgStateRequestFull", BitWriter().u32(to).u32(0), Delivery::ReliableUnordered);
        forced_ = reliable;
        if (onState) onState(v, from, to, reliable);
    } else if (name == "MsgEntity") {
        r.u8();
        uint32_t tick = r.u32();
        r.u32();
        std::string s = r.bytes(size_t(r.varI32()));
        Reader t = reader(s);
        Value v = schema_.readObject(t);
        if (t.at != s.size()) throw std::runtime_error("entity event: bytes left over");
        if (onEvent) onEvent(v, tick);
    } else if (onMessage) {
        onMessage(name, r);
    }
}

}  // namespace robust
