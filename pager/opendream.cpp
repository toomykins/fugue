#include "pager/opendream.h"
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <algorithm>
#include <cctype>
#include "account/store.h"
#include "pager/launch.h"
#include "pager/target.h"
#include "pager/text.h"

namespace fugue::pager {
namespace {
constexpr const char* kSays = "fugue_opendream: ";
constexpr const char* kMode = "opendream";
#ifdef FUGUE_HAVE_OPENDREAM
constexpr bool kHasMode = true;
#else
constexpr bool kHasMode = false;
#endif

std::string lower(std::string_view s) {
    std::string o(s);
    std::ranges::transform(o, o.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return o;
}
}  // namespace

bool isOpenDream(std::string_view addr) {
    const std::string s = lower(addr.substr(0, 8));
    return s.starts_with("ss14://") || s == "ss14s://";
}

std::optional<std::string> parseServer(std::string_view in, std::string* err) {
    const std::string s = trimSpace(in);
    if (!isOpenDream(s)) return parseTarget(s, err);
    auto fail = [&](const std::string& m) {
        if (err) *err = m;
        return std::nullopt;
    };
    const size_t scheme = s.find("://") + 3;
    const size_t slash = std::min(s.find('/', scheme), s.size());
    const std::string head = lower(std::string_view(s).substr(0, scheme));
    std::string place = s.substr(scheme, slash - scheme), path = s.substr(slash);
    while (path.ends_with('/')) path.pop_back();
    // It becomes part of a web address, and of a command line.
    auto plain = [](const std::string& t, std::string_view also) {
        return std::ranges::all_of(
            t, [&](unsigned char c) { return std::isalnum(c) || also.find(char(c)) != std::string_view::npos; });
    };
    if (place.empty() || place[0] == ':') return fail(goQuote(s) + " has no host");
    if (!plain(place, ".-_:[]") || !plain(path, ".-_/")) return fail(goQuote(s) + " is not an address");
    const size_t colon = place.rfind(':'), bracket = place.rfind(']');
    const bool port = colon != std::string::npos && (bracket == std::string::npos || colon > bracket);
    // The default ports are what the SS14 launcher uses.
    const auto at = parseTarget(port ? place : place + (head == "ss14s://" ? ":443" : ":1212"), err);
    if (!at) return std::nullopt;
    return head + *at + path;
}

std::string openDreamHelper(const std::string& selfExe, bool hasMode) {
    const QString named = qEnvironmentVariable("FUGUE_OPENDREAM");
    if (const QFileInfo f(named); !named.isEmpty() && f.isFile() && f.isExecutable()) return named.toStdString();
    return hasMode ? selfExe : std::string();
}

std::string openDreamHelper(const std::string& selfExe) { return openDreamHelper(selfExe, kHasMode); }

std::string openDreamDir() {
    const std::string d = account::fugueDir();
    return d.empty() ? d : d + "/opendream";
}

std::string ss14AccountPath() {
    const std::string d = openDreamDir();
    return d.empty() ? d : d + "/ss14-account";
}

std::string ss14AccountName() {
    QFile f(QString::fromStdString(ss14AccountPath()));  // the service, the name, and three more lines
    if (!f.open(QIODevice::ReadOnly)) return {};
    f.readLine(1024);
    return f.readLine(256).trimmed().toStdString();
}

std::vector<std::string> openDreamCommand(const std::string& helper, const std::string& addr,
                                          const std::vector<std::string>& game, bool asGuest) {
    std::vector<std::string> out{helper, kMode, "--join", addr, "--files", openDreamDir()};
    if (asGuest) out.insert(out.end(), {"--account", "none"});
    out.push_back("--");
    out.insert(out.end(), game.begin(), game.end());
    return out;
}

std::string openDreamError(const std::string& output) {
    const size_t at = output.rfind(kSays);
    if (at == std::string::npos) return {};
    const size_t from = at + std::string_view(kSays).size();
    std::string s = trimSpace(std::string_view(output).substr(from, output.find('\n', from) - from));
    if (s.empty()) return s;
    s[0] = char(std::toupper(uint8_t(s[0])));
    if (std::string_view(".!?").find(s.back()) == std::string_view::npos) s += '.';
    return s;
}

std::string ss14SignOut(const std::string& helper) {
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.setProcessEnvironment(childEnvironment());
    p.start(QString::fromStdString(helper), {kMode, "sign-out", "--files", QString::fromStdString(openDreamDir())});
    if (!p.waitForStarted(5000)) return "Could not start Fugue's OpenDream program.";
    p.closeWriteChannel();
    if (!p.waitForFinished(kAccountWaitMs)) {
        p.kill();
        p.waitForFinished(1000);
        return "The account service does not answer.";
    }
    if (p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0) return {};
    const std::string why = openDreamError(p.readAll().toStdString());
    return why.empty() ? "That did not work." : why;
}

}  // namespace fugue::pager
