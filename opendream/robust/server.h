// What a game server tells about itself over HTTP before anyone joins, and the library that says what it speaks.
#pragma once
#include <string>

namespace robust {

struct ServerInfo {
    std::string host;  // to join over UDP
    int port = 0;
    bool needsAccount = false;  // it lets no guest from here in
    std::string engine;         // its version
    std::string library;        // the file of its OpenDreamShared.dll, here
};

// address: ss14://host[:port] or ss14s://. The library is kept in folder, by its hash, and not fetched again.
// Throws a std::runtime_error with a text for the player, also when the server's engine is not one of engines.h.
ServerInfo askServer(const std::string& address, const std::string& folder);

// What the server answers at path, "/status" or "/info". Throws as above.
std::string askAbout(const std::string& address, const std::string& path);
// The sentence for the player when the engine that this answer to /info names is not one of engines.h, else "".
std::string unknownEngine(const std::string& info);

}  // namespace robust
