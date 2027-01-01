# pager

The launcher: account sign-in, server list, and joining a game by re-executing the binary as `fugue-qt client --connect ...`. The logic is Qt6::Core only; the window is Qt Widgets.

| file | role |
|---|---|
| `listing.*`, `target.*`, `text.*` | hub listing parser, `byond://` / `host:port` target parser, text helpers |
| `dsargv.*` | DreamSeeker's command-line grammar, for the `dreamseeker` name |
| `model.*` | status, checklist and the `-list` text |
| `accounts.*` | the two accounts, BYOND's and Space Station 14's: which one a server uses, the state of each, signing in and out |
| `accountcli.*` | `pager -login` and `-logout`, for either account |
| `signin.*`, `hublink.*` | username/password sign-in against the hub (one blocking connection with a deadline) |
| `hubcert.*` | login-certificate token for hub-registered servers |
| `clientaccount.*` | which account a client launch plays as |
| `cache.*` | what Preferences > Clear cache removes and keeps |
| `opendream.*` | `ss14://` servers: addresses, the helper process (`fugue-qt opendream`), its SS14 account |
| `launch.*` | join argv builder (no secrets), child environment without passwords or another account, headless join, the guest and auto-sign-in markers, `.desktop` install |
| `ui/pagerwindow.*` | the pager window; every glyph is drawn with QPainter (`icons.*`), the shared style is `look.*` |
| `ui/accountrow.*` | an account under the server list: its state, and Sign in, Sign out or Play as guest |
| `ui/signindialog.*` | the Sign in window: a page for each kind of account |
| `ui/accountcontrol.*` | runs what the window asks of the accounts; every join passes it, and waits there while its server's account is missing. `clearCache()` is all of Clear cache: the files (`cache.*`) and the SS14 sign-out |
| `ui/serverinfo.*` | what an `ss14://` server says of itself, for its page: asked through the `opendream` process, cleaned and cut |
| `ui/instance.*` | one launcher at a time, on a local socket: a second one hands over its link, or how a game ended (`RunningPager`, which waits 10 s in all). Of several that start at once a lock file beside the socket (`<name>.lock`) lets one take the name |
| `ui/display.*` | whether a display is named and answers, asked before a QApplication is made: Qt ends the process when there is none |
| `tool/` | `fugue-pager` helper and `fugue-pager-shot` (offscreen screenshots with a temp HOME) |

## The `opendream` process and the SS14 account

The launcher never talks to the SS14 account service itself. It runs `fugue-qt opendream sign-in`, `sign-out` and `--join`
([opendream/opendream.h](../opendream/opendream.h)), gives a password and a code on standard input, and reads the exit code and
the last `fugue_opendream: ` line, which is a sentence for the player. These exit codes are about the account:

| code | meaning | what the launcher does |
|---|---|---|
| 10 | the server only takes players with an account | keeps the join and opens Sign in |
| 11 | sign-in: the account needs a two-factor code | asks for it |
| 12 | sign-in: the code is wrong or too old | asks again |
| 13 | the account service does not know the sign-in any more | shows it as ended, keeps the join and opens Sign in; after a newer sign-in it only says so |

A game that ends with one of these makes the process end with 1. A sign-in that worked (0) prints a line `old-account <when>`
if the account it replaced could not be signed out at its service; `<when>` is the end of that one, and the
`fugue_opendream: ` line after it says why. The launcher shows both as a warning.

`ss14-account` is read and changed under a lock on its folder. `Ss14::signOut` removes what a process that failed has left, but
only if it is still the same account.

## The page of an `ss14://` server

When the player opens the page of such a server, or adds one, `ServerAsker` runs `fugue-qt opendream info --address <address>`.
That asks the server for `/status` and then `/info`, takes 64 KB of each at most, and prints three lines, each a JSON string:
the two answers as they came, and the sentence for an engine version that is not in `opendream/engines`, or nothing. The first
line is out before the second question is asked, so the page has the name and the players even when the rest never comes. The
launcher stops the process after 15 seconds, runs four at once at most, and asks a server again after a minute at the earliest.

How the launcher behaves for a player (modes, state files, environment) is in [docs/USAGE.md](../docs/USAGE.md); how
credentials are handled is in [SECURITY.md](../SECURITY.md).
