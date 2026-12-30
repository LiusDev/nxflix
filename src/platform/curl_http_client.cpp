#include "curl_http_client.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <iterator>
#include <memory>

namespace pp {
namespace {

// Bound API, playlist and subtitle replies to avoid unbounded memory growth.
constexpr size_t maxIdle = 5; // sockets are scarce on the console
constexpr size_t maxBody = 128 * 1024 * 1024;

struct Transfer {
    CURL *curl;
    const ByteSink &sink;
};

size_t onData(char *data, size_t size, size_t count, void *user) {
    const auto &transfer = *static_cast<Transfer *>(user);
    long status = 0;
    curl_easy_getinfo(transfer.curl, CURLINFO_RESPONSE_CODE, &status);
    if (status / 100 != 2) return size * count; // an error page
    return transfer.sink(data, size * count) ? size * count : 0; // 0 aborts the transfer
}

int onProgress(void *user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return static_cast<const CancelFlag *>(user)->load() ? 1 : 0;
}

} // namespace

CurlHttpClient::~CurlHttpClient() {
    for (auto &idle : idle_) curl_easy_cleanup(idle.curl);
}

HttpResponse CurlHttpClient::get(const std::string &url, const HttpHeaders &headers,
                                 const CancelFlag &cancel) {
    HttpResponse response;
    bool tooLarge = false;
    try {
        response.status = stream(url, headers, cancel, [&](const char *data, size_t size) {
            tooLarge = response.body.size() + size > maxBody;
            if (!tooLarge) response.body.append(data, size);
            return !tooLarge;
        });
    } catch (const ProviderError &) {
        if (tooLarge) throw ProviderError("The server's reply is too large.");
        throw;
    }
    return response;
}

long CurlHttpClient::stream(const std::string &url, const HttpHeaders &headers, const CancelFlag &cancel,
                            const ByteSink &sink) {
    const auto server = url.substr(0, url.find('/', url.find("://") + 3));
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(nullptr, curl_easy_cleanup);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto last = std::find_if(idle_.rbegin(), idle_.rend(), [&](const Idle &i) { return i.server == server; });
        if (last != idle_.rend()) {
            curl.reset(last->curl);
            idle_.erase(std::next(last).base());
        }
    }
    if (curl)
        curl_easy_reset(curl.get()); // keeps the connection
    else
        curl.reset(curl_easy_init());
    if (!curl) throw ProviderError("Out of memory while contacting the server.");

    curl_slist *list = nullptr;
    for (const auto &[name, value] : headers) list = curl_slist_append(list, (name + ": " + value).c_str());
    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> listOwner(list, curl_slist_free_all);

    Transfer transfer{curl.get(), sink};
    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, list);
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "nxflix/0.1");
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, followRedirects_ ? 1L : 0L);
    if (followRedirects_) {
        curl_easy_setopt(curl.get(), CURLOPT_MAXREDIRS, 5L);
#if LIBCURL_VERSION_NUM >= 0x075500
        curl_easy_setopt(curl.get(), CURLOPT_REDIR_PROTOCOLS_STR, "https");
#else
        curl_easy_setopt(curl.get(), CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTPS);
#endif
    }
    curl_easy_setopt(curl.get(), CURLOPT_PROXY, "");
#ifdef __SWITCH__
    // RomFS is exposed through devoptab on Switch, so libcurl can read this
    // bundle without a writable certificate installation on the SD card.
    curl_easy_setopt(curl.get(), CURLOPT_CAINFO, "romfs:/certs/ca-certificates.crt");
#endif
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    // Four times the default: on the console every read is a call to another process.
    curl_easy_setopt(curl.get(), CURLOPT_BUFFERSIZE, 64L * 1024);
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 8L);
    // Give up on silence, not on a large file over a slow link.
    curl_easy_setopt(curl.get(), CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_LOW_SPEED_TIME, 10L);
    curl_easy_setopt(curl.get(), CURLOPT_MAXAGE_CONN, 30L); // older ones may have died in sleep
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &transfer);
    curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, onProgress);
    curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA, &cancel);

    const auto code = curl_easy_perform(curl.get());
    if (code == CURLE_ABORTED_BY_CALLBACK) throw ProviderError("Cancelled.");
    if (code == CURLE_WRITE_ERROR) throw ProviderError("Cancelled."); // the sink stopped it
    if (code != CURLE_OK) {
        const auto message = std::string("Cannot reach the server (") + curl_easy_strerror(code) +
                             "). Check that it is running and that serverBaseUrl is correct.";
        if (code == CURLE_PEER_FAILED_VERIFICATION) throw ProviderError(message); // it would fail again
        // Its other idle connections are probably dead too, for instance after sleep.
        std::vector<Idle> dead;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto first = std::stable_partition(idle_.begin(), idle_.end(),
                                                     [&](const Idle &i) { return i.server != server; });
            dead.assign(first, idle_.end());
            idle_.erase(first, idle_.end());
        }
        for (auto &idle : dead) curl_easy_cleanup(idle.curl);
        throw ConnectionError(message);
    }
    long status = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    std::lock_guard<std::mutex> lock(mutex_);
    idle_.push_back({curl.get(), server});
    curl.release();
    if (idle_.size() > maxIdle) {
        curl.reset(idle_.front().curl); // closed on return
        idle_.erase(idle_.begin());
    }
    return status;
}

} // namespace pp
