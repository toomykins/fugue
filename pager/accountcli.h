// `fugue-qt pager -login` and `-logout`: the accounts from a terminal, BYOND's or, with -ss14, Space Station 14's.
#pragma once
#include <functional>
#include <string>
#include "account/store.h"
#include "pager/accounts.h"

namespace fugue::pager {

struct AccountCommand {
    AccountKind kind = AccountKind::Byond;
    bool logout = false;  // else sign in
    std::string account;  // "" = the saved one
    AccountTools tools;
};

// Asks the question and returns one line of standard input, which is not shown.
using Prompt = std::function<std::string(const std::string& question)>;

// Returns the exit code. The password is $FUGUE_BYOND_PASSWORD or $FUGUE_SS14_PASSWORD, else a line from prompt; a second
// factor, where the service asks for one, is $FUGUE_SS14_CODE or the next line.
int runAccountCommand(const AccountCommand& c, account::Config cfg, const Prompt& prompt);

}  // namespace fugue::pager
