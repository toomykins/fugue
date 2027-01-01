#include "server.h"
#include "engines.h"
#include "https.h"
#include "json.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sodium.h>
#include <stdexcept>
#include <zstd.h>

namespace robust {
namespace {

constexpr std::string_view kLibrary = "Assemblies/OpenDreamShared.dll";
constexpr size_t kMaxAbout = 64 << 10;
constexpr size_t kMaxManifest = 32 << 20, kMaxLibrary = 16 << 20;

[[noreturn]] void bad(const std::string& what) { throw std::runtime_error(what); }

std::string hashOf(const std::string& data) {
    uint8_t h[32];
    crypto_generichash(h, sizeof h, reinterpret_cast<const uint8_t*>(data.data()), data.size(), nullptr, 0);
    std::string out;
    for (uint8_t b : h) out += "0123456789ABCDEF"[b >> 4], out += "0123456789ABCDEF"[b & 15];
    return out;
}

bool isHash(const std::string& s) {
    return s.size() == 64 && std::ranges::all_of(s, [](unsigned char c) { return std::isxdigit(c); });
}

std::string get(const std::string& url, size_t limit) {
    const Answer a = fetch({.url = url, .limit = limit, .plain = true});
    if (a.status != 200) bad("the server answered with error " + std::to_string(a.status));
    return a.body;
}

// The host and port in host, host:port or [host]:port.
std::pair<std::string, int> split(const std::string& s, int port) {
    const size_t colon = s.rfind(':'), bracket = s.rfind(']');
    std::string host = s;
    if (colon != std::string::npos && (bracket == std::string::npos ? s.find(':') == colon : colon > bracket))
        host = s.substr(0, colon), port = std::atoi(s.c_str() + colon + 1);
    if (host.size() > 2 && host[0] == '[') host = host.substr(1, host.size() - 2);
    if (host.empty() || port < 1 || port > 65535) bad("not the address of a server: " + s);
    return {host, port};
}

uint32_t word(const std::string& s, size_t at) {
    if (at + 4 > s.size()) bad("the server's library came incomplete");
    uint32_t v = 0;
    for (size_t i = 0; i < 4; i++) v |= uint32_t(uint8_t(s[at + i])) << (8 * i);
    return v;
}

std::string download(const std::string& url, uint32_t index) {
    std::string body;
    for (int i = 0; i < 4; i++) body += char(index >> (8 * i));
    const Answer a = fetch({.url = url,
                            .body = body,
                            .type = "application/octet-stream",
                            .headers = "X-Robust-Download-Protocol: 1\r\n",
                            .limit = kMaxLibrary,
                            .plain = true});
    if (a.status != 200) bad("the server answered with error " + std::to_string(a.status));
    const bool compressed = word(a.body, 0) & 1;
    const size_t size = word(a.body, 4), packed = compressed ? word(a.body, 8) : 0, from = compressed ? 12 : 8;
    if (size > kMaxLibrary || a.body.size() - from < (packed ? packed : size))
        bad("the server's library came incomplete");
    if (!packed) return a.body.substr(from, size);
    std::string out(size, 0);
    if (ZSTD_decompress(out.data(), size, a.body.data() + from, packed) != size)
        bad("the server's library came damaged");
    return out;
}

// The library's hash and its place in a manifest: a heading, then a line for each file with its hash and its path.
std::pair<std::string, uint32_t> find(const std::string& manifest) {
    uint32_t n = 0;
    size_t at = manifest.find('\n');
    if (at == std::string::npos || manifest.substr(0, at) != "Robust Content Manifest 1")
        bad("the server's list of files makes no sense");
    for (at++; at < manifest.size(); n++) {
        const size_t end = std::min(manifest.find('\n', at), manifest.size());
        if (end - at == 65 + kLibrary.size() && std::string_view(manifest).substr(at + 65, kLibrary.size()) == kLibrary)
            return {manifest.substr(at, 64), n};
        at = end + 1;
    }
    bad("This is not an OpenDream server.");
}

struct Place {
    std::string host;
    int port;
    std::string url;  // what the paths of the server's web addresses follow
};

Place placeOf(const std::string& address) {
    const bool tls = address.starts_with("ss14s://");
    if (!tls && !address.starts_with("ss14://")) bad("not the address of a server: " + address);
    std::string place = address.substr(tls ? 8 : 7);
    std::string path;
    if (const size_t slash = place.find('/'); slash != std::string::npos)
        path = place.substr(slash), place.resize(slash);
    while (path.ends_with('/')) path.pop_back();
    const auto [host, port] = split(place, tls ? 443 : 1212);
    const std::string literal = host.find(':') == std::string::npos ? host : "[" + host + "]";
    return {host, port, (tls ? "https://" : "http://") + literal + ":" + std::to_string(port) + path};
}

}  // namespace

std::string askAbout(const std::string& address, const std::string& path) {
    const std::string body = get(placeOf(address).url + path, kMaxAbout);
    if (body.size() > kMaxAbout) bad("the server's answer is too long");
    return body;
}

std::string unknownEngine(const std::string& info) {
    const std::string engine = jsonField(info, "build/engine_version");
    const auto known = knownEngines();
    if (engine.empty() || std::ranges::find(known, engine) != known.end()) return {};
    const bool shown = engine.size() <= 32 && std::ranges::all_of(engine, [](unsigned char c) {
                           return std::isalnum(c) || c == '.' || c == '-' || c == '+';
                       });
    return "This server runs " + (shown ? "version " + engine : std::string("a version")) +
           " of its engine, which this Fugue does not know. A newer Fugue may.";
}

ServerInfo askServer(const std::string& address, const std::string& folder) {
    if (sodium_init() < 0) bad("cannot check what the server sends");
    const Place place = placeOf(address);
    ServerInfo s;
    s.host = place.host, s.port = place.port;
    const std::string info = get(place.url + "/info", 1 << 20);

    if (std::string at = jsonField(info, "connect_address"); !at.empty()) {
        if (at.starts_with("udp://")) at = at.substr(6);
        std::tie(s.host, s.port) = split(at, s.port);
    }
    // By default a server lets guests from its own machine in all the same, and its answer does not say.
    const bool here = s.host == "localhost" || s.host == "::1" || s.host.starts_with("127.");
    s.needsAccount = !here && jsonField(info, "auth/mode") == "Required";
    s.engine = jsonField(info, "build/engine_version");
    if (s.engine.empty()) bad("The server does not say what it runs.");
    if (const std::string problem = unknownEngine(info); !problem.empty()) bad(problem);

    std::string wanted = jsonField(info, "build/manifest_hash");
    std::ranges::transform(wanted, wanted.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    if (!isHash(wanted)) bad("The server does not say where its files are.");
    s.library = folder + "/" + wanted + ".dll";
    if (std::filesystem::exists(s.library)) return s;

    const bool own = jsonField(info, "build/acz") == "true";
    const std::string manifestUrl = own ? place.url + "/manifest.txt" : jsonField(info, "build/manifest_url");
    const std::string downloadUrl = own ? place.url + "/download" : jsonField(info, "build/manifest_download_url");
    if (manifestUrl.empty() || downloadUrl.empty()) bad("The server does not say where its files are.");
    const std::string manifest = get(manifestUrl, kMaxManifest);
    if (hashOf(manifest) != wanted) bad("The server's list of files is not the one it promised.");
    const auto [hash, index] = find(manifest);
    const std::string library = download(downloadUrl, index);
    if (hashOf(library) != hash) bad("The server's library is not the one it promised.");

    std::filesystem::create_directories(folder);
    const std::string next = s.library + ".new";
    std::ofstream out(next, std::ios::binary);
    out << library;
    out.close();
    if (!out) bad("cannot write " + next);
    std::filesystem::rename(next, s.library);
    return s;
}

}  // namespace robust
