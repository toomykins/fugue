// Text helpers for the chat and browser-output rules of the world model.
// Decode-chat-HTML = URL query-unescape or the raw text; strip-chat-markup = `<[^>]+>` removal then HTML unescape.
// The named-entity table is a subset of HTML5 (see htmltext.cpp).
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace fugue::model {

// URL query-unescape; on error (a '%' not followed by two hex digits) returns `raw` unchanged.
std::string decodeChatHTML(std::string_view raw);
// `<[^>]+>` removed, then HTML unescape.
std::string stripChatMarkup(std::string_view markup);
// HTML escape: & ' < > " -> &amp; &#39; &lt; &gt; &#34;
std::string htmlEscape(std::string_view s);
// The <tag>...</tag> blocks of a client.script, in order. DM Script sends each to the player's terminal; a <STYLE>
// block is the terminal's style sheet. Tag names are lower-cased; an unclosed block runs to the end of the script.
struct ScriptBlock {
    std::string tag, inner, whole;
};
std::vector<ScriptBlock> scriptTagBlocks(std::string_view script);
// The CSS of every <STYLE> block, joined by newlines, with element names lowered (Qt matches only lower case), at most
// kMaxScriptStyleSheet bytes: Qt re-parses the sheet on every write of a chat log, so a server cannot make that cost
// unbounded.
inline constexpr size_t kMaxScriptStyleSheet = 256 * 1024;
std::string scriptStyleSheet(std::string_view script);

}  // namespace fugue::model
