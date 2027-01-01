// The accounts a player can have, one per kind of server: BYOND's for byond:// addresses, Space Station 14's for ss14://.
// Each stands on its own. The server decides which one a join uses (accountFor); no account is ever used on a server of
// another kind. A third kind is one more AccountType in accounts.cpp.
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "account/store.h"

namespace fugue::pager {

enum class AccountKind { Byond, Ss14 };
AccountKind accountFor(std::string_view addr);

enum class AccountState {
    None,      // nobody is signed in and nothing was chosen
    Guest,     // the player chose to play as a guest
    SignedIn,  // ready to play
    Ended,     // the account is known, but has to sign in again
};
struct AccountStatus {
    AccountKind kind = AccountKind::Byond;
    AccountState state = AccountState::None;
    std::string name;                         // of an account that is SignedIn or Ended
    std::optional<account::Timestamp> until;  // when its sign-in ends, where that is known; also of one hidden by Guest
    bool handedOver = false;                  // Fugue was started with an account, which joins use in place of this one
    bool operator==(const AccountStatus&) const = default;
};
inline constexpr const char* kHandedOverAccount = "the one Fugue was started with";
std::string accountDay(const account::Timestamp& t);  // "2030-01-31", UTC
std::string describeAccount(const AccountStatus& s);  // "Someone, signed in until 2030-01-31"

struct AccountResult {
    bool ok = false;
    std::string name;        // signed in: the name as the service spells it
    std::string savedTo;     // signed in: the file that holds the sign-in, or the key it was made from
    std::string error;       // a sentence for the player
    std::string detail;      // for the log
    bool needsCode = false;  // the second factor is missing or wrong
    std::string warning;     // signed in, but the player has to know this about the account from before
};

// What the player has to know about a sign-out, "" when it went well. was, is: the account before and after it.
std::string signOutProblem(const AccountStatus& was, const AccountStatus& is, const AccountResult& r);

// What signing in and out works with; a copy can go to another thread.
struct AccountTools {
    std::string keytxt;   // BYOND: Config::keytxt
    std::string hubAddr;  // BYOND: another hub, for tests
    std::string helper;   // SS14: openDreamHelper()
};

class AccountType {
public:
    AccountType(AccountKind kind, const char* name, const char* guestFile, const char* createUrl, const char* forgotUrl,
                const char* about, bool mayNeedCode)
        : kind(kind),
          name(name),
          guestFile(guestFile),
          createUrl(createUrl),
          forgotUrl(forgotUrl),
          about(about),
          mayNeedCode(mayNeedCode) {}
    virtual ~AccountType() = default;

    const AccountKind kind;
    const char* const name;       // as the player knows it
    const char* const guestFile;  // under ~/.fugue/qt: the marker of "Play as guest" (launch.h)
    const char* const createUrl;  // web pages: a new account, a forgotten password
    const char* const forgotUrl;
    const char* const about;  // a sentence for the Sign in window
    const bool mayNeedCode;   // the service can ask for a second factor

    // Whether this Fugue can use such an account at all; if not, nothing about it is shown.
    virtual bool available(const AccountTools&) const { return true; }
    // From files only, never the network.
    virtual AccountStatus status(const account::Config& cfg) const = 0;
    // Both block, for two minutes at most, and touch no Config: call setSaved afterwards. An SS14 account that was signed in
    // here before is signed out at its service once the new one is saved.
    virtual AccountResult signIn(const AccountTools& t, const std::string& name, const std::string& password,
                                 const std::string& code) const = 0;
    // Nobody is signed in here afterwards, also when ok is false: then the service could not be told.
    virtual AccountResult signOut(const AccountTools& t) const = 0;
    // Records who is signed in ("" = nobody) in cfg, for a kind that keeps it there: then true, and the caller saves cfg.
    virtual bool setSaved(account::Config&, const std::string&) const { return false; }
    // Remembers "Play as guest". Refused while a usable account is signed in, for a kind that would then use it.
    virtual bool playAsGuest(account::Config& cfg, std::string* err = nullptr) const = 0;
};

const std::vector<const AccountType*>& accountTypes();  // in the order they are shown
const AccountType& accountType(AccountKind kind);

// Whether Fugue was started with an SS14 sign-in in its environment (ROBUST_AUTH_TOKEN); it comes before the saved one.
bool ss14HandedOver();

// The program that joins OpenDream servers with the words before its own arguments, from a join command (openDreamCommand).
std::vector<std::string> openDreamProgram(std::vector<std::string> joinCommand);

}  // namespace fugue::pager
