// A Space Station 14 account, which Robust servers check players with. The account's token goes to the account service only.
#pragma once
#include <stdexcept>
#include <string>
#include <string_view>

namespace robust {

struct Account {
    std::string service = "https://auth.spacestation14.com/";
    std::string token, id, name;  // id: a GUID
    std::string expires;          // as the service wrote it

    explicit operator bool() const { return !token.empty(); }
};

// signIn: the account has a second factor.
struct CodeRefused : std::runtime_error {
    explicit CodeRefused(bool wrong)
        : std::runtime_error(wrong ? "That two-factor code is wrong or too old."
                                   : "This account needs a two-factor code."),
          wrong(wrong) {}
    const bool wrong;  // else there was none
};
// The service does not know the token any more. replaced: another one has been saved since.
struct SignInEnded : std::runtime_error {
    explicit SignInEnded(bool replaced = false)
        : std::runtime_error(replaced ? "Your SS14 sign-in was replaced by a newer one during the game. Join again."
                                      : "Your SS14 sign-in has ended. Sign in again.") {}
};

// All of these throw a std::runtime_error with a text for the player. They block, for some 10 s at most.
// code: for accounts with a second factor, else empty
Account signIn(const std::string& service, const std::string& name, const std::string& password,
               const std::string& code);
// Asks for a new token when the old one is about to end. False if the account has to sign in again.
bool renew(Account& a);
void signOut(const Account& a);
// Tells the service that the account is joining the server that shares this hash with it.
void announce(const Account& a, std::string_view hash);
bool announceRefused();  // whether that has failed with SignInEnded, on any thread

// The file is for its owner's eyes only. No file, or a bad one: no account.
Account loadAccount(const std::string& path);
void saveAccount(const std::string& path, const Account& a);
bool ended(const Account& a);  // by its date
// Records in the file that the sign-in with this token has ended now, unless it holds another one by now: false if that is a
// good one. Does not throw.
bool endAccount(const std::string& path, const std::string& token);

}  // namespace robust
