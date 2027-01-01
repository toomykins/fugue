// Compact mobile skin: the in-page half. A server's stat browser (tg / Bee statbrowser.html in a BROWSER control) draws
// its tabs as a wrapping strip of buttons. On a phone that strip eats the screen, so an injected script folds it into one
// "<current tab> v" button that opens a full-height list of the tabs.
//
// Detection looks at structure, not at one server's class names: a tab container is an element with three or more
// element children that are all short single-line labels of the same kind, near the top of the page; a container with
// id "menu" or role "tablist" wins a tie. The page's own tab elements are never replaced: they are only hidden, and a
// pick in the list calls click() on the page's own element, so its handlers, state and tabs added or removed at runtime
// stay in sync (a MutationObserver keeps the label and the list current). If nothing matches, the page is untouched.
#pragma once
#include <QString>

namespace fugue::shell {

// The script, with the page's initial state. It defines window.__fugueCompactTabs(on) so the host can switch a loaded
// page. Empty when the build does not offer compact mode, so a desktop page is byte-identical to before.
QString statTabsCompactScript(bool initiallyOn, bool statusOffered = false, bool pageStatCollapsed = false);

}  // namespace fugue::shell
