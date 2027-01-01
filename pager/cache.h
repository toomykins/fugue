// Clear cache: the only code that deletes cached BYOND sign-ins. Logout keeps ~/.fugue/identity-<ckey>.
// Removes exactly:
//   ~/.fugue/identity-*        every cached sign-in (account/store.h identityPath)
//   ~/.fugue/qt/pager-guest*   the remembered "Play as guest" choice of each kind of account (launch.h guestChoicePath)
//   ~/.fugue/opendream         what OpenDream servers sent; the folder stays, as the program locks it (opendream/opendream.cpp)
//   ~/.fugue/opendream/ss14-account   listed here, but removed by a sign-out, which its service has to be told of: the whole
//                              of Clear cache is AccountControl::clearCache (ui/accountcontrol.h)
//   ~/.fugue/rsc               every server's resource store, by RscStore::clear's rule (the client's default cache)
//   ~/.fugue/web               the webview profile's storage (localStorage/IndexedDB/cache); its contents, not the dir.
//                              Refused (with an error) while a live client holds <web>/.lock.
//   ~/.fugue/cauth.txt         the login-certificate cache (net/cauth.h); the next login mints a fresh key
// Kept: pager.json, pager-no-autosignin, byond-sid and sid (the computer_id source), client.log, macros, everything
// else under ~/.fugue, and ~/.byond. A game that a clicked link started without the launcher is not known here. An explicit $FUGUE_IDENTITY is not scanned: it is not our cache.
// Qt-free; $HOME-relative only.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include "pager/accounts.h"

namespace fugue::pager {

struct CacheItem {
    std::string what;    // text shown in the Clear cache confirmation
    std::string path;    // the file, or the rsc dir
    uint64_t files = 0;  // 1 for a single file
    uint64_t bytes = 0;
    std::optional<AccountKind> signIn = {};  // this is a saved sign-in, to this kind of account
    bool ends = false;                       // and still good at its service, where Clear cache ends it
};
struct CachePlan {
    std::vector<CacheItem>
        items;  // identity files (sorted by name), the guest flag, the rsc cache, the cauth cache; absent ones omitted
    uint64_t files() const;
    uint64_t bytes() const;
    bool empty() const { return items.empty(); }
};

// The <ckey> of every regular ~/.fugue/identity-<ckey>, sorted. Signing in to one needs no password: the identity is the sign-in.
std::vector<std::string> savedSignInNames();
// What Clear cache would remove right now (reads only).
CachePlan planClearCache();
// The confirmation text: one line per item with its size, then what is kept.
std::string describeClearCache(const CachePlan& p);
// "12.3 MiB" / "512 bytes" style.
std::string humanBytes(uint64_t n);
// Removes what planClearCache() finds now, re-scanned so nothing outside the rule is touched. *err receives the first
// failure; removal continues past it. Not the SS14 sign-in (above).
CachePlan clearCache(std::string* err = nullptr);

}  // namespace fugue::pager
