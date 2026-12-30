#pragma once
#include <mutex>
#include <string>
#include <vector>

#include "../core/http_client.hpp"

namespace pp {

// Call curl_global_init() once before use. Thread-safe.
class CurlHttpClient : public IHttpClient {
public:
    // Redirects are for GitHub, never for the media server.
    explicit CurlHttpClient(bool followRedirects = false) : followRedirects_(followRedirects) {}
    ~CurlHttpClient() override;
    HttpResponse get(const std::string &url, const HttpHeaders &headers,
                     const CancelFlag &cancel) override;
    long stream(const std::string &url, const HttpHeaders &headers, const CancelFlag &cancel,
                const ByteSink &sink) override;

private:
    // Idle CURL handles, oldest first. Each keeps its connection open, which
    // saves the next request to the same server a TCP (and TLS) handshake.
    struct Idle {
        void *curl;
        std::string server;
    };
    const bool followRedirects_;
    std::mutex mutex_;
    std::vector<Idle> idle_;
};

} // namespace pp
