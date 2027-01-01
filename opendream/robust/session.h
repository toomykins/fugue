// A player on a Robust server: the login, the handshakes, and messages by name. Knows nothing of any game.
#pragma once
#include "account.h"
#include "lidgren.h"
#include "schema.h"

#include <array>
#include <memory>

namespace robust {

class Session {
public:
    // user: the name to ask for, if account is empty or the server does not use accounts
    Session(Schema& schema, const std::string& host, int port, std::string user, Account account = {});

    void poll(int waitMs);
    void send(const std::string& name, const BitWriter& body, Delivery delivery);
    void event(const Value& v);  // raises an entity event on the server
    void close(std::string_view reason) { net_.close(reason); }
    void acknowledge(uint32_t tick) {
        tick_ = tick;
        send("MsgStateAck", BitWriter().u32(tick), Delivery::Unreliable);
    }

    std::function<void(const std::string& name, BitReader& body)> onMessage;  // whatever is not handled here
    // reliable: the server takes it as received and will not send its contents again
    std::function<void(const Value& state, uint32_t from, uint32_t to, bool reliable)> onState;
    std::function<void(const Value& event, uint32_t tick)> onEvent;  // tick: of the state it belongs with
    // A message this side could not read. The connection goes on.
    std::function<void(const std::string& name, const std::string& error)> onUnread;

    bool loggedIn() const { return loggedIn_; }
    const std::string& user() const { return user_; }
    Connection& net() { return net_; }

private:
    void login();
    void answerLogin(BitReader& r);
    void prove(BitReader& r);
    void sendProof();
    bool open(BitReader r);  // decrypts r into plain_
    void transmit(BitWriter w, Delivery delivery);
    void receive(BitReader r, bool reliable);
    void handle(const std::string& name, BitReader& r, bool reliable);
    void dispatch(const std::string& name, BitReader& r, bool reliable);

    Schema& schema_;
    Connection net_;
    std::string user_;
    uint32_t tick_ = 0, sequence_ = 0;
    bool forced_ = false;  // the last state was one the server forced through
    // The newest state that may be lost. Those before it add nothing, and decoding each would hold up a slow machine:
    // the server's first state is large, and what comes meanwhile cannot be used without it.
    std::string state_;
    // A login with an account: the server's challenge is answered once the account service has heard of it.
    struct Joining;
    Account account_;
    std::shared_ptr<Joining> joining_;
    std::array<uint8_t, 32> key_{};
    uint64_t nonce_ = 1;
    Bytes plain_;
    bool encrypted_ = false;
    bool sentLogin_ = false, loggedIn_ = false;
    std::map<int, std::string> names_{{0, "MsgStringTableEntries"}};
    std::map<std::string, int> ids_;
};

std::string inflateRaw(std::string_view data);
std::string unzstd(std::string_view data, size_t limit);

}  // namespace robust
