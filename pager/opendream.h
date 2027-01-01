// Joining OpenDream servers: ss14:// addresses, and the helper that plays between such a server and this client. The
// helper is Fugue itself in its `opendream` mode (opendream/opendream.h), always as a process of its own, since it reads a
// library the server sends; a build without that mode joins BYOND servers only. It starts the client itself, so a join is
// still one process here. It also signs in to SS14 and keeps that account's token; the password passes through its
// standard input and is kept nowhere.
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "opendream/opendream.h"  // the helper's exit codes

namespace fugue::pager {

bool isOpenDream(std::string_view addr);  // starts with ss14:// or ss14s://, in any case

// parseTarget for both kinds of server: host:port for BYOND, ss14[s]://host:port[/path] for OpenDream.
std::optional<std::string> parseServer(std::string_view s, std::string* err = nullptr);

// The program to start: $FUGUE_OPENDREAM where that is one, else selfExe if this build has the mode, else "". It is started
// with the word `opendream` before its other arguments.
std::string openDreamHelper(const std::string& selfExe);
std::string openDreamHelper(const std::string& selfExe, bool hasMode);
std::string openDreamDir();     // ~/.fugue/opendream: the token, and what those servers sent
std::string ss14AccountPath();  // in it
std::string ss14AccountName();  // "" when not signed in

// The command that joins addr with the client command `game`, which must hold {address} where its address goes.
// asGuest: without the saved account, should there be one.
std::vector<std::string> openDreamCommand(const std::string& helper, const std::string& addr,
                                          const std::vector<std::string>& game, bool asGuest = false);
// The sentence for the player in what it printed, "" when there is none.
std::string openDreamError(const std::string& output);

// The program gives the account service a minute for each answer. Before it can change the account file, it may have to wait
// for an answer to a join; a sign-out that was stopped before that would be undone by the join.
inline constexpr int kAccountWaitMs = 130000;
// Blocks, for some seconds and two minutes at most. "" on success, else a sentence for the player.
std::string ss14SignOut(const std::string& helper);

}  // namespace fugue::pager
