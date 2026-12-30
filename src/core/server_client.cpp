#include "server_client.hpp"

#include <chrono>
#include <cstdio>
#include <system_error>
#include <thread>

#include "json_fields.hpp"

namespace pp {

HttpHeaders ServerClient::headers() const {
    if (config_.apiKey.empty()) return {};
    return {{"X-Api-Key", config_.apiKey}};
}

Url ServerClient::api(const std::string &path) const {
    Url url = config_.server; // path ends with '/'
    url.path += path;
    return url;
}

// Apart from pictures, the one place that turns a server-supplied reference
// into something we will contact, so the one place that enforces "configured server only".
Url ServerClient::mediaUrl(const Url &base, const std::string &reference) const {
    const auto url = resolveUrl(base, reference);
    if (!url) fields::malformed("invalid media address");
    if (!sameOrigin(*url, config_.server))
        throw ProviderError("Blocked: this title points to " + url->host + ":" +
                            std::to_string(url->port) + ", which is not the configured server.");
    return *url;
}

static void requireOk(long status) {
    if (status == 200) return;
    if (status == 401 || status == 403)
        throw StatusError("The server refused access. Check apiKey in config.json.");
    if (status == 404) throw StatusError("The server does not have this item (404).");
    if (status >= 300 && status < 400)
        throw StatusError("The server redirects elsewhere. Set serverBaseUrl to its final address.");
    throw StatusError("The server reported an error (HTTP " + std::to_string(status) + ").");
}

std::string ServerClient::fetch(const Url &url, const CancelFlag &cancel) const {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    for (int attempt = 1;; ++attempt) {
        // Not after a long silence twice: the user would rather know.
        const bool last = attempt == 3 || Clock::now() - start > std::chrono::seconds(12);
        std::string reason;
        try {
            auto response = http_.get(url.str(), headers(), cancel);
            const bool overloaded = response.status == 500 || (response.status >= 502 && response.status <= 504);
            if (!overloaded || last) {
                requireOk(response.status);
                return std::move(response.body);
            }
            reason = "HTTP " + std::to_string(response.status);
        } catch (const ConnectionError &e) {
            if (last || cancel) throw;
            reason = e.what();
        }
        std::fprintf(stderr, "%s: attempt %d: %s\n", url.path.c_str(), attempt, reason.c_str());
        const auto until = Clock::now() + std::chrono::milliseconds(attempt == 1 ? 400 : 1500);
        while (Clock::now() < until) {
            if (cancel) throw ProviderError("Cancelled.");
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
}

Url ServerClient::pictureUrl(const std::string &reference) const {
    const auto url = resolveUrl(config_.server, reference);
    if (!url) fields::malformed("invalid picture address");
    return *url;
}

std::string ServerClient::fetchPicture(const Url &url, const CancelFlag &cancel) const {
    // Once: the UI asks again later, and other pictures are waiting.
    const auto response = http_.get(url.str(), sameOrigin(url, config_.server) ? headers() : HttpHeaders{}, cancel);
    if (response.status != 200) throw StatusError("HTTP " + std::to_string(response.status));
    return response.body;
}

void ServerClient::stream(const Url &url, const CancelFlag &cancel, const ByteSink &sink) const {
    requireOk(http_.stream(url.str(), headers(), cancel, sink));
}

std::vector<ServerClient::Fetched> ServerClient::fetchAll(const std::vector<Url> &urls,
                                                          const CancelFlag &cancel) const {
    std::vector<Fetched> out(urls.size());
    std::atomic<size_t> next{0};
    auto work = [&] {
        for (size_t i; (i = next++) < urls.size();) {
            try {
                out[i].body = fetch(urls[i], cancel);
            } catch (const std::exception &e) {
                out[i].error = e.what();
            }
        }
    };
    // Six at once, counting this thread: the console has few socket sessions.
    std::vector<std::thread> helpers;
    try {
        while (helpers.size() < 5 && helpers.size() + 1 < urls.size()) helpers.emplace_back(work);
    } catch (const std::system_error &) { // no more threads; carry on with these
    }
    work();
    for (auto &helper : helpers) helper.join();
    return out;
}

} // namespace pp
