#pragma once
#include <string>
#include <utility>
#include <vector>

#include "provider.hpp"
#include "segment.hpp"

namespace pp {

struct HttpResponse {
    long status = 0;
    std::string body; // may be empty unless status is 2xx
};

using HttpHeaders = std::vector<std::pair<std::string, std::string>>;

// The connection failed or broke. Asking again may help.
struct ConnectionError : ProviderError {
    using ProviderError::ProviderError;
};

// Throws ProviderError when no HTTP response arrives. Never follows redirects.
class IHttpClient {
public:
    virtual ~IHttpClient() = default;
    virtual HttpResponse get(const std::string &url, const HttpHeaders &headers,
                             const CancelFlag &cancel) = 0;

    // Passes the body of a 200 reply to `sink` as it arrives and returns the
    // status. Throws when the transfer breaks, or when `sink` returns false.
    virtual long stream(const std::string &url, const HttpHeaders &headers, const CancelFlag &cancel,
                        const ByteSink &sink) {
        const auto response = get(url, headers, cancel);
        if (response.status == 200 && !response.body.empty() && !sink(response.body.data(), response.body.size()))
            throw ProviderError("Cancelled.");
        return response.status;
    }
};

} // namespace pp
