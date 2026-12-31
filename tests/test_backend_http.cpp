// The backend provider and stream proxy over real HTTP, against
// tools/media_backend_mock.py or a running copy of it.
#include <arpa/inet.h>
#include <curl/curl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <map>
#include <mutex>
#include <thread>

#include "../src/core/backend_media_provider.hpp"
#include "../src/core/hls.hpp"
#include "../src/platform/curl_http_client.hpp"
#include "../src/platform/hls_proxy.hpp"
#include "check.hpp"
#include "deafen.hpp"

using namespace pp;

// Canned upstream, for replies the mock never sends.
struct CannedHttp : IHttpClient {
    std::map<std::string, std::string> replies;
    std::mutex mutex;
    std::vector<std::string> requested;
    HttpHeaders headers;
    std::atomic_bool hang{false}, cancelled{false};
    HttpResponse get(const std::string &url, const HttpHeaders &h, const CancelFlag &cancel) override {
        {
            std::lock_guard<std::mutex> lock(mutex);
            requested.push_back(url);
            headers = h;
        }
        while (hang) {
            if (cancel) {
                cancelled = true;
                throw ProviderError("Cancelled.");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        const auto it = replies.find(url);
        return it == replies.end() ? HttpResponse{404, ""} : HttpResponse{200, it->second};
    }
    size_t count() {
        std::lock_guard<std::mutex> lock(mutex);
        return requested.size();
    }
    std::atomic_int breaks{0}; // transfers to cut off half way
    size_t piece = 4096;
    std::atomic_int stops{0};  // transfers the proxy gave up
    long stream(const std::string &url, const HttpHeaders &h, const CancelFlag &cancel, const ByteSink &sink) override {
        const auto r = get(url, h, cancel);
        if (r.status != 200) return r.status;
        const bool broken = breaks > 0 && breaks-- > 0;
        const size_t end = broken ? r.body.size() / 2 : r.body.size();
        for (size_t at = 0; at < end; at += piece)
            if (!sink(r.body.data() + at, std::min<size_t>(piece, end - at))) {
                ++stops;
                throw ProviderError("Cancelled.");
            }
        if (broken) throw ProviderError("Connection lost.");
        return r.status;
    }
};

template <typename F>
static std::string errorOf(F f) {
    try {
        f();
    } catch (const ProviderError &e) {
        return e.what();
    }
    return "";
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const CancelFlag go{false};
    CurlHttpClient http;
    {
        const auto config = parseConfig("{\"serverApi\":\"backend\",\"serverBaseUrl\":\"" + std::string(argv[1]) + "\"}").config;
        HlsProxy proxy(config, http);
        BackendMediaProvider provider(config, http, [&](const StreamRequest &r) { return proxy.route(r); });
        CHECK(provider.getHome(go).sections.size() == 3);
        CHECK(provider.search("mẫu", go).size() == 2);
        const auto series = provider.getTitle("sample-series", go);
        CHECK(series.episodes.size() == 3 && series.summary.title == "Sample Series");
        std::FILE *media = std::fopen("tools/media/subs/eng.vtt", "rb"); // the last file it makes
        if (!media) {
            std::printf("media checks skipped: run tools/make_test_media.sh\n");
        } else {
            std::fclose(media);
            const auto source = provider.getPlayback("sample-series", "s2e1", 720, go);
            const auto master = parseHls(http.get(source.url, {}, go).body);
            CHECK(master.variants.size() == 1 && master.variants[0].height == 720 && master.subtitles.size() == 2);
            CHECK(source.maxBandwidth == 1500000 && source.subtitles.size() == 2);

            {
                for (const auto &s : source.subtitles) CHECK(http.get(s.url, {}, go).body.compare(0, 6, "WEBVTT") == 0);
                for (const char *layout : {"rawa", "iend"}) {
                    const auto base = proxy.route({*parseUrl("http://x/apng/"), {}}) + layout;
                    const auto init = http.get(base + "/v720_init.mp4", {}, go);
                    CHECK(init.status == 200 && init.body.compare(4, 4, "ftyp") == 0);
                    CHECK(http.get(base + "/v720_000.m4s", {}, go).body.substr(4, 4).find("PNG") == std::string::npos);
                }
            }
        }
    }
    { // A server that drops the first connection, and later one that it had kept open
        const int listener = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof address;
        CHECK(bind(listener, reinterpret_cast<sockaddr *>(&address), length) == 0 && listen(listener, 5) == 0);
        getsockname(listener, reinterpret_cast<sockaddr *>(&address), &length);
        std::thread server([&] {
            for (const bool answers : {false, true, true}) {
                const int fd = accept(listener, nullptr, nullptr);
                char request[2048];
                if (recv(fd, request, sizeof request, 0) > 0 && answers) {
                    const std::string reply = "HTTP/1.1 200 OK\r\nContent-Length: 11\r\n\r\n{\"list\":[]}";
                    send(fd, reply.data(), reply.size(), 0);
                }
                close(fd);
            }
        });
        const auto config = parseConfig("{\"serverBaseUrl\":\"http://127.0.0.1:" + std::to_string(ntohs(address.sin_port)) + "\"}").config;
        BackendMediaProvider provider(config, http, [](const StreamRequest &) { return ""; });
        for (int i = 0; i < 2; ++i) CHECK(errorOf([&] { provider.search("x", go); }).empty());
        server.join();
        close(listener);
    }
    {
        CannedHttp upstream;
        const auto config = parseConfig(R"({"serverBaseUrl":"http://nas:1/app","apiKey":"k"})").config;
        HlsProxy proxy(config, upstream);
        const auto local = proxy.route({*parseUrl("http://nas:1/"), {}});
        upstream.replies["http://nas:1/x.m3u8"] =
            "#EXTM3U\r\n#EXT-X-KEY:METHOD=AES-128,URI=\"http://evil/key\"\r\n#EXT-X-MAP:URI=\"http://nas:1/i.mp4\",X=1\n"
            "a.ts\n/b.ts\nhttp://nas:1/c.ts?t=1\nhttps://evil/d.ts\n//evil/e.ts\n";
        CHECK(http.get(local + "x.m3u8", {}, go).body ==
              "#EXTM3U\n#EXT-X-KEY:METHOD=AES-128,URI=\"/blocked\"\n#EXT-X-MAP:URI=\"" + local + "i.mp4\",X=1\n"
              "a.ts\n/b.ts\n" + local + "c.ts?t=1\n/blocked\n/blocked\n");
        {
            std::lock_guard<std::mutex> lock(upstream.mutex);
            CHECK(upstream.headers == (HttpHeaders{{"X-Api-Key", "k"}}));
        }
        CHECK(http.get(local + "missing", {}, go).status == 502);
        upstream.replies["http://nas:1/seg"] = "0123456789";
        const auto part = http.get(local + "seg", {{"Range", "bytes=2-4"}}, go);
        CHECK(part.status == 206 && part.body == "234");
        CHECK(http.get(local + "seg", {{"Range", "bytes=7-"}}, go).body == "789");
        CHECK(http.get(local + "seg", {{"Range", "bytes=10-"}}, go).status == 416);
        {
            std::lock_guard<std::mutex> lock(upstream.mutex);
            for (const auto &url : upstream.requested) CHECK(url.find("http://nas:1/") == 0);
        }

        // Wrapped, and the connection to the server breaks twice
        std::string film(3000000, 0);
        for (size_t i = 0; i < film.size(); ++i) film[i] = char(i * 7 + i / 251);
        const auto n = film.size();
        const std::string wrapped = std::string("\x89PNG\r\n\x1a\n", 8) + char(n >> 24) + char(n >> 16) + char(n >> 8) +
                                    char(n) + "raWa" + film + "CRC!";
        upstream.replies["http://nas:1/film"] = wrapped;
        CHECK(http.get(local + "film", {}, go).body == film);
        upstream.breaks = 2;
        CHECK(http.get(local + "film", {{"Range", "bytes=0-"}}, go).body == film);
        CHECK(http.get(local + "film", {{"Range", "bytes=9-12"}}, go).body == film.substr(9, 4));
        // Cut short for good: mpv must see an error, not a complete file
        upstream.breaks = 3;
        CHECK(errorOf([&] { http.get(local + "film", {}, go); }) != "");
        upstream.breaks = 0;
        // A picture without a segment is a refusal: asked for once, and not passed on
        const std::string webp = std::string("RIFF\x40\0\0\0WEBPVP8X", 16) + std::string(56, 0);
        const auto empty = std::string("\x89PNG\r\n\x1a\n", 8) + std::string("\0\0\0\1IHDRxCRC!\0\0\0\0IENDCRC!", 25);
        CHECK(!proxy.refused());
        for (const auto &picture : {webp, empty}) {
            upstream.replies["http://nas:1/no"] = picture;
            for (const size_t piece : {1, 3, 5, 4096})
                for (const HttpHeaders &h : {HttpHeaders{}, HttpHeaders{{"Range", "bytes=2-"}}}) {
                    upstream.piece = piece;
                    proxy.route({*parseUrl("http://nas:1/m.m3u8"), {{"/m.m3u8", "#EXTM3U\n"}}});
                    const auto asked = upstream.count();
                    const auto reply = http.get(local + "no", h, go);
                    CHECK(reply.status == 403 && reply.body.empty() && upstream.count() == asked + 1);
                    CHECK(proxy.refused() && !proxy.refused());
                    // The player may insist; the server is left alone until the next stream
                    CHECK(http.get(local + "no", h, go).status == 403 && http.get(local + "film", h, go).status == 403);
                    CHECK(upstream.count() == asked + 1 && !proxy.refused());
                }
        }
        upstream.piece = 4096;
        proxy.route({*parseUrl("http://nas:1/m.m3u8"), {{"/m.m3u8", "#EXTM3U\n"}}});
        upstream.replies["http://nas:1/after"] = empty + film;
        CHECK(http.get(local + "after", {}, go).body == film && !proxy.refused());
        // Cut off by the network, the same picture is only a broken transfer, and tried again
        upstream.replies["http://nas:1/no"] = empty;
        upstream.breaks = 3;
        CHECK(http.get(local + "no", {}, go).status == 502 && !proxy.refused());
        upstream.breaks = 0;
        // Files already fetched are served without asking the server
        const auto before = upstream.count();
        proxy.route({*parseUrl("http://nas:1/m.m3u8"),
                     {{"/m.m3u8", "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=2\nb.m3u8\n"}, {"/w", wrapped}}});
        CHECK(http.get(local + "m.m3u8", {}, go).body == "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=2\nb.m3u8\n");
        CHECK(http.get(local + "w", {}, go).body == film);
        CHECK(upstream.count() == before);

        // A paused player reads slowly; the server's side finishes regardless
        std::string slow;
        std::atomic_int stopsBefore{upstream.stops.load()};
        http.stream(local + "film", {}, go, [&](const char *d, size_t size) {
            if (slow.empty()) std::this_thread::sleep_for(std::chrono::seconds(1));
            slow.append(d, size);
            return true;
        });
        CHECK(slow == film && upstream.stops == stopsBefore);
        // A seek closes the connection
        CHECK(errorOf([&] { http.stream(local + "film", {}, go, [](const char *, size_t) { return false; }); }) != "");
        CHECK(http.get(local + "seg", {}, go).body == "0123456789");

        // One connection serves many requests
        const int connections = proxy.accepted();
        for (int i = 0; i < 5; ++i) http.get(local + "seg", {}, go);
        CHECK(proxy.accepted() <= connections + 1);

        // The listening socket dies in silence: the next stream gets one that works
        const auto portOf = [](const std::string &url) { return std::atoi(url.c_str() + url.rfind(':') + 1); };
        deafen(portOf(local));
        const auto again = proxy.route({*parseUrl("http://nas:1/"), {}});
        CHECK(errorOf([&] { CHECK(CurlHttpClient().get(again + "seg", {}, go).body == "0123456789"); }) == "");

        // Shutting down in mid-request cancels it and does not wait
        upstream.hang = true;
        CancelFlag stop{false};
        std::thread client([&] {
            try {
                http.get(local + "seg", {}, stop);
            } catch (const ProviderError &) {
            }
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const auto start = std::chrono::steady_clock::now();
        { HlsProxy *p = &proxy; p->~HlsProxy(); new (p) HlsProxy(config, upstream); }
        CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(2));
        CHECK(upstream.cancelled);
        stop = true;
        upstream.hang = false;
        client.join();
    }
    curl_global_cleanup();
    return report("backend_http");
}
