#pragma once
#include <regex>
#include <string>
#include <string_view>

namespace fugue::pager {

inline std::string redactSecretParams(std::string_view text) {
    static const std::regex worldQuery(
        R"((byond://[^/?\s"']*[.:][^/?\s"']*/?\?)[^\s"'#]*?(?=[:.,;)\]]*(?:[\s"'#]|$)))",
        std::regex::icase | std::regex::optimize);
    static const std::regex named(
        R"(([?&])(token|access_token|refresh_token|id_token|auth|auth_token|authorization|session|session_id|sessionid|sid|password|passwd|pass|pwd|secret|client_secret|api_key|apikey|ticket|jwt|sig|signature|cert|otp)=[^&\s"'#]*)",
        std::regex::icase | std::regex::optimize);
    std::string result(text);
    result = std::regex_replace(result, worldQuery, "$1<params>");
    return std::regex_replace(result, named, "$1$2=<redacted>");
}

}  // namespace fugue::pager
