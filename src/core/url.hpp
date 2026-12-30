#pragma once
#include <optional>
#include <string>

namespace pp {

struct Url {
    std::string scheme; // "http" or "https"
    std::string host;   // lower case
    int port = 0;       // always filled in
    std::string path;   // starts with '/', includes any query

    std::string str() const;
};

// Accepts absolute http(s) URLs only. Rejects user:password@, IPv6 literals,
// whitespace and control characters.
std::optional<Url> parseUrl(const std::string &text);

bool sameOrigin(const Url &a, const Url &b);

// RFC 3986 reference resolution, without fragments. nullopt if the result is
// not an http(s) URL.
std::optional<Url> resolveUrl(const Url &base, const std::string &reference);

std::string percentEncode(const std::string &text);

} // namespace pp
