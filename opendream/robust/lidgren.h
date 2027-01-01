// The client half of Lidgren.Network's protocol: one connection over UDP, with ordered and unordered reliable
// delivery, acknowledgements and fragments. Runs on the caller's thread.
#pragma once
#include "bits.h"
#include <array>
#include <deque>
#include <functional>
#include <map>
#include <memory>

namespace robust {

enum class Delivery : uint8_t {
    Unreliable = 1,
    UnreliableSequenced = 2,
    ReliableUnordered = 34,
    ReliableSequenced = 35,
    ReliableOrdered = 67
};

class Connection {
public:
    enum class State { Connecting, Connected, Closed };

    Connection(const std::string& host, int port);  // throws std::runtime_error when the name has no address
    ~Connection();
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    std::function<void(BitReader, bool reliable)> onMessage;

    void poll(int waitMs);  // receives, acknowledges, resends and pings
    void send(BitWriter message, Delivery delivery, int channel = 0);
    void close(std::string_view reason);

    State state() const { return state_; }
    const std::string& reason() const { return reason_; }
    double roundTrip() const { return rtt_; }

    double loss = 0;  // drops this share of packets in both directions, for tests

private:
    static constexpr int kSequences = 1024, kWindow = 64;
    struct Packet {
        Bytes data;
        size_t bits = 0;
        int group = 0, totalBits = 0, chunkSize = 0, chunk = 0;  // group > 0: a fragment
    };
    struct Sent {
        Packet packet;
        double at = 0;
        bool acked = true;
    };
    struct Sender {
        std::deque<Packet> queue;
        int start = 0, next = 0;
        std::array<Sent, kWindow> window;
    };
    struct Receiver {
        int next = 0;
        std::array<bool, kWindow> early{};
        std::array<std::unique_ptr<Packet>, kWindow> held;
    };
    struct Group {
        Bytes data;
        std::vector<bool> have;
        size_t count = 0;
        int totalBits = 0, chunkSize = 0;
        double at = 0;
    };

    void receive(const uint8_t* d, size_t n);
    void library(int type, const uint8_t* d, size_t n);
    void user(int type, int sequence, bool fragment, const uint8_t* d, size_t bits);
    void release(Packet p, bool fragment, bool reliable);
    void acknowledge(int type, int sequence);
    void write(int type, int sequence, const Packet& p);
    void writeLibrary(int type, const BitWriter& w);
    void flush();
    void raw(const Bytes& packet);
    void heartbeat();

    int fd_ = -1;
    State state_ = State::Connecting;
    std::string reason_;
    double start_, connectAt_ = -1e9, pingAt_ = 0, deadline_ = 0, rtt_ = 0.1;
    int attempts_ = 0, group_ = 0;
    uint8_t ping_ = 0;
    uint64_t id_;
    uint32_t lossSeed_ = 1;
    Bytes out_;
    std::vector<std::pair<uint8_t, uint16_t>> acks_;
    std::map<int, Sender> senders_;
    std::map<int, Receiver> receivers_;
    std::map<int, Group> groups_;
};

}  // namespace robust
