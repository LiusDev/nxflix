// What every provider needs to talk to the configured server, and only to it.
// Pictures are the exception: a catalog may keep them on another host.
#pragma once
#include "config.hpp"
#include "http_client.hpp"

namespace pp {

class ServerClient {
public:
    ServerClient(const Config &config, IHttpClient &http) : config_(config), http_(http) {}

    Url api(const std::string &path) const; // below serverBaseUrl
    // Resolves an address the server sent. Throws unless it is on that server.
    Url mediaUrl(const Url &base, const std::string &reference) const;
    // Tries up to three times if the connection fails or the server is overloaded.
    std::string fetch(const Url &url, const CancelFlag &cancel) const;
    // The same for posters and backdrops, which may be on any http(s) host.
    // Other hosts are not sent the API key.
    Url pictureUrl(const std::string &reference) const;
    std::string fetchPicture(const Url &url, const CancelFlag &cancel) const;
    void stream(const Url &url, const CancelFlag &cancel, const ByteSink &sink) const;
    // Fetches several files at once. A failure is reported in that file's error.
    struct Fetched {
        std::string body, error;
    };
    std::vector<Fetched> fetchAll(const std::vector<Url> &urls, const CancelFlag &cancel) const;
    HttpHeaders headers() const;
    const Config &config() const { return config_; }

private:
    Config config_;
    IHttpClient &http_;
};

} // namespace pp
