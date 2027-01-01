// One HTTP request at a time.
#pragma once
#include <string>

namespace robust {

struct Answer {
    int status = 0;
    std::string body;
};
struct Request {
    std::string url;
    std::string body;  // sent with POST when type is set, else this is a GET
    std::string type;
    std::string headers;     // whole lines, each with its end
    size_t limit = 1 << 20;  // of the answer
    bool plain = false;      // whether http may be used beyond this machine
};
// Redirects are not followed. Throws a std::runtime_error with a text for the player.
Answer fetch(const Request& r);
// For what must stay secret: https, or this machine.
Answer post(const std::string& url, const std::string& json, const std::string& authorization = "");

}  // namespace robust
