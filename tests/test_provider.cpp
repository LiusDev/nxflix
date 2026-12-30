#include <map>

#include "../src/core/catalog.hpp"
#include "../src/core/hls.hpp"
#include "../src/core/http_media_provider.hpp"
#include "check.hpp"

using namespace pp;

struct FakeHttp : IHttpClient {
    std::map<std::string, HttpResponse> replies;
    std::vector<std::string> requested;
    HttpHeaders lastHeaders;
    HttpResponse get(const std::string &url, const HttpHeaders &headers, const CancelFlag &) override {
        requested.push_back(url);
        lastHeaders = headers;
        const auto it = replies.find(url);
        return it == replies.end() ? HttpResponse{404, ""} : it->second;
    }
};

template <typename F>
static std::string errorOf(F f) {
    try {
        f();
    } catch (const ProviderError &e) {
        return e.what();
    }
    return "(no error)";
}
static bool has(const std::string &s, const char *part) { return s.find(part) != std::string::npos; }

int main() {
    const CancelFlag go{false};
    FakeHttp http;
    const auto config =
        parseConfig(R"({"serverBaseUrl":"http://nas:8080/app","apiKey":"secret"})").config;
    HttpMediaProvider provider(config, http);
    const std::string root = "http://nas:8080/app/";

    // Home
    http.replies[root + "api/home"] = {200, R"({"sections":[
        {"title":"Movies","items":[{"id":"m1","type":"movie","title":"Phở","year":2024,"extra":[1]}]},
        {"title":"Empty"}]})"};
    const auto home = provider.getHome(go).sections;
    CHECK(home.size() == 2 && home[0].items.size() == 1 && home[1].items.empty());
    CHECK(home[0].items[0].title == "Phở" && home[0].items[0].year == 2024);
    CHECK(home[0].items[0].type == MediaType::Movie);
    CHECK(http.lastHeaders == (HttpHeaders{{"X-Api-Key", "secret"}}));

    // Search
    http.replies[root + "api/search?q=a%20%26b"] = {200, R"({"items":[{"id":"s1","type":"series","title":"S"}]})"};
    const auto found = provider.search("a &b", go);
    CHECK(found.size() == 1 && found[0].type == MediaType::Series && found[0].year == 0);

    // Series mapping sorts seasons and episodes
    http.replies[root + "api/titles/s%2F1"] = {200, R"({"id":"s/1","type":"series","title":"S","description":null,
        "seasons":[{"number":2,"episodes":[{"id":"e3","number":1,"title":"C"}]},
                   {"number":1,"episodes":[{"id":"e2","number":2,"title":"B","durationSeconds":61.5},{"id":"e1","number":1}]}]})"};
    const auto series = provider.getTitle("s/1", go);
    CHECK(series.episodes.size() == 3);
    CHECK(series.episodes[0].id == "e1" && series.episodes[1].id == "e2" && series.episodes[2].id == "e3");
    CHECK(series.episodes[1].durationSeconds == 61 && series.episodes[2].season == 2);

    // Episode selection
    CHECK((seasonsOf(series) == std::vector<int>{1, 2}));
    CHECK(episodesOf(series, 1).size() == 2 && episodesOf(series, 2)[0].id == "e3" && episodesOf(series, 9).empty());
    CHECK(findEpisode(series, "e2")->title == "B" && !findEpisode(series, "nope"));

    // Movie mapping
    http.replies[root + "api/titles/m1"] = {200, R"({"id":"m1","type":"movie","title":"M","description":"d","durationSeconds":90})"};
    const auto movie = provider.getTitle("m1", go);
    CHECK(movie.episodes.empty() && movie.description == "d" && movie.durationSeconds == 90);

    // Playback: relative URLs, headers, variant choice
    http.replies[root + "api/titles/s%2F1/playback?episode=e2"] = {200, R"({"url":"media/e2/master.m3u8","title":"B",
        "subtitles":[{"url":"/subs/e2.vtt","language":"vie","title":"Tiếng Việt"}]})"};
    http.replies[root + "media/e2/master.m3u8"] = {200,
        "#EXTM3U\r\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",NAME=\"x,y\",URI=\"audio/vi.m3u8\"\r\n"
        "#EXT-X-STREAM-INF:CODECS=\"hvc1,mp4a\",BANDWIDTH=5000000,RESOLUTION=1920x1080\r\n1080.m3u8\r\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=2000000,AVERAGE-BANDWIDTH=9,RESOLUTION=1280x720\r\n720.m3u8\r\n"};
    auto source = provider.getPlayback("s/1", "e2", 720, go);
    CHECK(source.url == root + "media/e2/master.m3u8" && source.maxBandwidth == 2000000);
    CHECK(source.subtitles.size() == 1 && source.subtitles[0].url == "http://nas:8080/subs/e2.vtt");
    CHECK(source.headers == (HttpHeaders{{"X-Api-Key", "secret"}}));
    CHECK(provider.getPlayback("s/1", "e2", 1080, go).maxBandwidth == 5000000);

    // Only the configured server may be contacted
    auto playback = [&](const std::string &json) {
        http.replies[root + "api/titles/m1/playback"] = {200, json};
        return errorOf([&] { provider.getPlayback("m1", "", 720, go); });
    };
    http.requested.clear();
    CHECK(has(playback(R"({"url":"http://evil/x.m3u8"})"), "evil"));
    CHECK(has(playback(R"({"url":"http://nas:9090/x.m3u8"})"), "nas:9090"));
    CHECK(has(playback(R"({"url":"file:///x"})"), "invalid media address"));
    CHECK(has(playback(R"({"url":"x.m3u8","subtitles":[{"url":"//evil/s.vtt"}]})"), "evil"));
    for (const auto &url : http.requested) CHECK(has(url, "http://nas:8080/app/api/"));
    http.replies[root + "x.m3u8"] = {200, "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1\nhttps://cdn.example/v.m3u8\n"};
    CHECK(has(playback(R"({"url":"x.m3u8"})"), "cdn.example"));
    http.replies[root + "x.m3u8"] = {200, "#EXTM3U\n#EXT-X-KEY:METHOD=AES-128,URI=\"http://keys/k\"\n#EXTINF:4,\na.ts\n"};
    CHECK(has(playback(R"({"url":"x.m3u8"})"), "keys"));
    http.replies[root + "x.m3u8"] = {200, "<html>"};
    CHECK(has(playback(R"({"url":"x.m3u8"})"), "not an HLS"));
    CHECK(has(playback(R"({})"), "\"url\""));

    // Malformed replies and HTTP errors
    auto homeError = [&](long status, const std::string &body) {
        http.replies[root + "api/home"] = {status, body};
        return errorOf([&] { provider.getHome(go); });
    };
    CHECK(has(homeError(200, "nope"), "unexpected reply"));
    CHECK(has(homeError(200, R"({"sections":{}})"), "not a list"));
    CHECK(has(homeError(200, R"({"sections":[1]})"), "unexpected reply"));
    CHECK(has(homeError(200, R"({"sections":[{"title":"t","items":[{"id":"","type":"movie","title":"x"}]}]})"), "\"id\""));
    CHECK(has(homeError(200, R"({"sections":[{"title":"t","items":[{"id":"1","type":"live","title":"x"}]}]})"), "live"));
    CHECK(has(homeError(200, R"({"sections":[{"title":"t","items":[{"id":"1","type":"movie","title":"x","year":"y"}]}]})"), "year"));
    CHECK(has(homeError(200, R"({"top":[]})"), "\"serverApi\": \"backend\""));
    CHECK(has(homeError(401, ""), "apiKey"));
    CHECK(has(homeError(302, ""), "redirects"));
    CHECK(has(homeError(500, ""), "500"));
    CHECK(!has(homeError(500, ""), "secret"));

    // HLS edge cases
    CHECK(pickVariant(HlsPlaylist{}, 720) == nullptr);
    auto pick = [](std::vector<HlsVariant> variants) {
        HlsPlaylist playlist;
        playlist.variants = std::move(variants);
        return pickVariant(playlist, 720)->uri;
    };
    CHECK(pick({{"a", 9, 2160, ""}, {"b", 5, 1080, ""}}) == "b");
    CHECK(pick({{"audio", 1, 0, ""}, {"b", 5, 1080, ""}}) == "b");
    CHECK(pick({{"a", 1, 0, ""}, {"b", 5, 0, ""}}) == "b");
    CHECK(parseHls("#EXTM3U\n#EXTINF:4,\nseg.ts\n").variants.empty());

    // Languages and time
    CHECK(languageAliases("vie") == "vie,vi" && languageAliases("xx") == "xx" && languageAliases("").empty());
    CHECK(sameLanguage("vie", "vi-VN") && !sameLanguage("vie", "eng") && !sameLanguage("", ""));
    CHECK(formatTime(245) == "4:05" && formatTime(3723) == "1:02:03" && formatTime(-1) == "0:00");
    return report("provider");
}
