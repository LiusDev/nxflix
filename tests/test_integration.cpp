// The real provider and libcurl client against tools/mock_server.py.
#include <curl/curl.h>

#include "../src/core/catalog.hpp"
#include "../src/core/http_media_provider.hpp"
#include "../src/platform/curl_http_client.hpp"
#include "check.hpp"

using namespace pp;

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
    const std::string server = argv[1];
    auto configFor = [](const std::string &url, const std::string &key) {
        return parseConfig("{\"serverBaseUrl\":\"" + url + "\",\"apiKey\":\"" + key + "\"}").config;
    };
    const CancelFlag go{false}, cancelled{true};
    CurlHttpClient http;
    HttpMediaProvider provider(configFor(server, "test-key"), http);

    const auto home = provider.getHome(go).sections;
    CHECK(home.size() == 2 && home[0].items.size() == 3);
    CHECK(provider.search("đèn", go).size() == 1);

    const auto series = provider.getTitle("harbor-nine", go);
    CHECK((seasonsOf(series) == std::vector<int>{1, 2}));
    const auto episode = episodesOf(series, 1).at(1);
    const auto source = provider.getPlayback(series.summary.id, episode.id, 720, go);
    CHECK(source.url == server + "/media/fmp4/master.m3u8");
    CHECK(source.subtitles.size() == 2 && source.subtitles[0].url == server + "/media/subs/vie.vtt");
    const auto hd = provider.getPlayback("lantern-river", "", 1080, go);
    CHECK(hd.maxBandwidth > provider.getPlayback("lantern-river", "", 720, go).maxBandwidth);

    CHECK(errorOf([&] { provider.getPlayback("broken-reel", "", 720, go); }).find("404") != std::string::npos);
    CHECK(errorOf([&] { provider.getHome(cancelled); }) == "Cancelled.");
    HttpMediaProvider wrongKey(configFor(server, "bad"), http);
    CHECK(errorOf([&] { wrongKey.getHome(go); }).find("apiKey") != std::string::npos);
    HttpMediaProvider down(configFor("http://127.0.0.1:1", ""), http);
    CHECK(errorOf([&] { down.getHome(go); }).find("Cannot reach") != std::string::npos);
    curl_global_cleanup();
    return report("integration");
}
