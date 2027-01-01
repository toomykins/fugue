// Backend-neutral helpers for the Android native WebView bridge: the bridge JavaScript (same semantics as the
// WebEngine DocumentCreation script in browserpane.cpp), safe inline-script wrapping, and HTML insertion before the
// page's own scripts. Shared so host tests can pin the real snippet/escaping/insertion behaviour.
#pragma once
#include <QString>

namespace fugue::shell {

// Wrap JavaScript in an inline <script> tag with any </script sequence escaped to <\/script.
QString fugueScriptTag(const QString& javascript);

// The stock DreamSeeker bridge script (window.cef_to_byond, hubStorage, BYOND.winget/winset/command/topic,
// domainStorage, byond-ready and the jQuery-ordered READY post).
QString fugueBridgeScript(const QString& bridgeUrl, const QString& host, quint64 document);

// fugueBridgeScript wrapped by fugueScriptTag.
QString fugueBridgeSnippet(const QString& bridgeUrl, const QString& host, quint64 document);

// Insert an HTML snippet before any page script: after <head...> when present, else after the doctype, else at the front.
QString insertHtmlSnippet(const QString& html, const QString& snippet);

}  // namespace fugue::shell
