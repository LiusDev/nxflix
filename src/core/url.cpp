#include "url.hpp"

#include <vector>

namespace pp {
namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; }
bool isAlnum(char c) {
    return (c >= '0' && c <= '9') || (lower(c) >= 'a' && lower(c) <= 'z');
}

std::string toLower(std::string s) {
    for (char &c : s) c = lower(c);
    return s;
}

bool hasScheme(const std::string &s) {
    const auto colon = s.find(':');
    return colon != std::string::npos && colon > 0 && colon < s.find_first_of("/?#");
}

std::string removeDotSegments(const std::string &path) {
    std::vector<std::string> out;
    bool trailingSlash = false;
    size_t pos = 1; // path starts with '/'
    while (pos <= path.size()) {
        auto end = path.find('/', pos);
        const bool last = end == std::string::npos;
        if (last) end = path.size();
        const auto segment = path.substr(pos, end - pos);
        trailingSlash = last && (segment.empty() || segment == "." || segment == "..");
        if (segment == "..") {
            if (!out.empty()) out.pop_back();
        } else if (segment != "." && !(last && segment.empty())) {
            out.push_back(segment);
        }
        pos = end + 1;
    }
    std::string result;
    for (const auto &s : out) result += "/" + s;
    if (trailingSlash || result.empty()) result += "/";
    return result;
}

} // namespace

std::string Url::str() const {
    const bool standard = (scheme == "http" && port == 80) || (scheme == "https" && port == 443);
    return scheme + "://" + host + (standard ? "" : ":" + std::to_string(port)) + path;
}

std::optional<Url> parseUrl(const std::string &text) {
    for (unsigned char c : text)
        if (c <= 0x20 || c == 0x7f || c == '\\') return std::nullopt;

    Url url;
    const auto schemeEnd = text.find("://");
    if (schemeEnd == std::string::npos) return std::nullopt;
    url.scheme = toLower(text.substr(0, schemeEnd));
    if (url.scheme != "http" && url.scheme != "https") return std::nullopt;

    const auto start = schemeEnd + 3;
    const auto authorityEnd = std::min(text.find_first_of("/?#", start), text.size());
    const auto authority = text.substr(start, authorityEnd - start);

    const auto colon = authority.find(':');
    url.host = toLower(authority.substr(0, colon));
    if (url.host.empty()) return std::nullopt;
    for (char c : url.host)
        if (!isAlnum(c) && c != '.' && c != '-' && c != '_') return std::nullopt;

    url.port = url.scheme == "https" ? 443 : 80;
    if (colon != std::string::npos) {
        const auto port = authority.substr(colon + 1);
        if (port.empty() || port.size() > 5) return std::nullopt;
        int value = 0;
        for (char c : port) {
            if (c < '0' || c > '9') return std::nullopt;
            value = value * 10 + (c - '0');
        }
        if (value < 1 || value > 65535) return std::nullopt;
        url.port = value;
    }

    url.path = text.substr(authorityEnd);
    url.path = url.path.substr(0, url.path.find('#'));
    if (url.path.empty() || url.path[0] != '/') url.path = "/" + url.path;
    return url;
}

bool sameOrigin(const Url &a, const Url &b) {
    return a.scheme == b.scheme && a.host == b.host && a.port == b.port;
}

std::optional<Url> resolveUrl(const Url &base, const std::string &reference) {
    std::string ref = reference.substr(0, reference.find('#'));
    if (hasScheme(ref)) return parseUrl(ref);
    if (ref.rfind("//", 0) == 0) return parseUrl(base.scheme + ":" + ref);

    const auto basePath = base.path.substr(0, base.path.find('?'));
    const auto refQuery = std::min(ref.find('?'), ref.size());
    const auto refPath = ref.substr(0, refQuery);
    auto query = ref.substr(refQuery);

    std::string path;
    if (refPath.empty()) {
        path = basePath;
        if (query.empty()) query = base.path.substr(basePath.size());
    } else if (refPath[0] == '/') {
        path = removeDotSegments(refPath);
    } else {
        path = removeDotSegments(basePath.substr(0, basePath.rfind('/') + 1) + refPath);
    }

    Url result = base;
    result.path = path + query;
    return parseUrl(result.str()); // re-validates characters
}

std::string percentEncode(const std::string &text) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : text) {
        if (isAlnum(char(c)) || c == '-' || c == '.' || c == '_' || c == '~') {
            out += char(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

} // namespace pp
