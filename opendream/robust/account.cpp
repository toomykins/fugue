#include "account.h"
#include "https.h"
#include "json.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <unistd.h>

namespace robust {
namespace {

std::string need(const std::string& json, std::string_view name) {
    std::string s = jsonField(json, name);
    if (s.empty()) throw std::runtime_error("the account service's answer lacks its " + std::string(name));
    return s;
}

[[noreturn]] void refused(const Answer& a) {
    const std::string why = jsonField(a.body, "errors");
    throw std::runtime_error(why.empty() ? "the account service answered with error " + std::to_string(a.status) : why);
}

bool good(const Answer& a) { return a.status >= 200 && a.status < 300; }

std::atomic<bool> gRefused = false;

// When it ends; nothing if the service wrote that in some other way.
std::optional<std::time_t> endOf(const Account& a) {
    std::tm t{};
    if (std::sscanf(a.expires.c_str(), "%d-%d-%dT%d:%d:%d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min,
                    &t.tm_sec) != 6)
        return {};
    t.tm_year -= 1900, t.tm_mon--;
    return timegm(&t);
}

}  // namespace

Account signIn(const std::string& service, const std::string& name, const std::string& password,
               const std::string& code) {
    std::string body = "{\"username\":" + jsonQuoted(name) + ",\"password\":" + jsonQuoted(password);
    if (!code.empty()) body += ",\"tfaCode\":" + jsonQuoted(code);
    const Answer a = post(service + "api/auth/authenticate", body + "}");
    if (const std::string why = good(a) ? "" : jsonField(a.body, "code"); why == "TfaRequired" || why == "TfaInvalid")
        throw CodeRefused(why == "TfaInvalid");
    if (!good(a)) refused(a);
    return {service, need(a.body, "token"), need(a.body, "userId"), need(a.body, "username"),
            need(a.body, "expireTime")};
}

bool renew(Account& a) {
    if (const auto end = endOf(a); end && *end - std::time(nullptr) > 15 * 24 * 3600) return true;
    const Answer r = post(a.service + "api/auth/refresh", "{\"token\":" + jsonQuoted(a.token) + "}");
    if (r.status == 401) return false;
    if (!good(r)) refused(r);
    a.token = need(r.body, "newToken"), a.expires = need(r.body, "expireTime");
    return true;
}

void signOut(const Account& a) {
    const Answer r = post(a.service + "api/auth/logout", "{\"token\":" + jsonQuoted(a.token) + "}");
    if (!good(r)) refused(r);
}

void announce(const Account& a, std::string_view hash) {
    const Answer r = post(a.service + "api/session/join", "{\"hash\":" + jsonQuoted(hash) + "}", "SS14Auth " + a.token);
    if (r.status == 401) {
        gRefused = true;
        throw SignInEnded();
    }
    if (!good(r)) refused(r);
}

bool announceRefused() { return gRefused; }

Account loadAccount(const std::string& path) {
    std::ifstream in(path);
    Account a;
    if (std::getline(in, a.service) && std::getline(in, a.name) && std::getline(in, a.id) &&
        std::getline(in, a.expires) && std::getline(in, a.token))
        return a;
    return {};
}

void saveAccount(const std::string& path, const Account& a) {
    // Written beside it first, so that a crash cannot leave half a file.
    const std::string next = path + ".new",
                      text = a.service + "\n" + a.name + "\n" + a.id + "\n" + a.expires + "\n" + a.token + "\n";
    unlink(next.c_str());
    const int fd = open(next.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    const bool written = fd >= 0 && write(fd, text.data(), text.size()) == ssize_t(text.size());
    if (fd >= 0) close(fd);
    if (!written || std::rename(next.c_str(), path.c_str())) throw std::runtime_error("cannot write " + path);
}

bool ended(const Account& a) {
    const auto end = endOf(a);
    return end && *end <= std::time(nullptr);
}

bool endAccount(const std::string& path, const std::string& token) {
    Account a = loadAccount(path);
    if (!a || a.token != token) return !a || ended(a);
    const std::time_t now = std::time(nullptr);
    char text[32];
    std::strftime(text, sizeof text, "%Y-%m-%dT%H:%M:%SZ", std::gmtime(&now));
    a.expires = text;
    try {
        saveAccount(path, a);
    } catch (const std::exception&) {}  // then the service refuses it again
    return true;
}

}  // namespace robust
