#include "../src/core/config.hpp"
#include "../src/core/settings.hpp"
#include "check.hpp"

using namespace pp;

static std::string resolved(const char *base, const char *ref) {
    const auto url = resolveUrl(*parseUrl(base), ref);
    return url ? url->str() : "(none)";
}

static bool rejects(const std::string &json, const std::string &mention) {
    const auto r = parseConfig(json);
    for (const auto &e : r.errors)
        if (e.find(mention) != std::string::npos) return true;
    return false;
}

int main() {
    // URL parsing
    CHECK(parseUrl("http://192.168.1.20:8080")->str() == "http://192.168.1.20:8080/");
    CHECK(parseUrl("HTTPS://Nas.Local/a?b=1#c")->str() == "https://nas.local/a?b=1");
    CHECK(parseUrl("http://h:80/x")->str() == "http://h/x");
    for (const char *bad : {"", "nas.local", "ftp://h/", "http://", "http://h:0/", "http://h:99999/",
                            "http://h:x/", "http://u:p@h/", "http://h/a b", "http://h/a\r\nX: y", "file:///etc"})
        CHECK(!parseUrl(bad));

    // Relative media URLs
    const char *base = "http://h:8080/app/";
    CHECK(resolved(base, "media/a.m3u8") == "http://h:8080/app/media/a.m3u8");
    CHECK(resolved(base, "/media/a.m3u8") == "http://h:8080/media/a.m3u8");
    CHECK(resolved(base, "../m/./a.m3u8?t=/../1") == "http://h:8080/m/a.m3u8?t=/../1");
    CHECK(resolved(base, "../../../a") == "http://h:8080/a");
    CHECK(resolved("http://h/v/master.m3u8?x=1", "720/index.m3u8") == "http://h/v/720/index.m3u8");
    CHECK(resolved("http://h/v/master.m3u8?x=1", "?y=2") == "http://h/v/master.m3u8?y=2");
    CHECK(resolved("https://h/v/", "//other/x") == "https://other/x");
    CHECK(resolved(base, "http://other/x") == "http://other/x");
    CHECK(resolved(base, "file:///etc/passwd") == "(none)");
    CHECK(resolved(base, "a b") == "(none)");
    CHECK(sameOrigin(*parseUrl("http://H/a"), *parseUrl("http://h:80/b")));
    CHECK(!sameOrigin(*parseUrl("http://h/"), *parseUrl("https://h/")));
    CHECK(!sameOrigin(*parseUrl("http://h/"), *parseUrl("http://h:8080/")));
    CHECK(percentEncode("Phở & a/b") == "Ph%E1%BB%9F%20%26%20a%2Fb");

    // Config
    const auto good = parseConfig(R"({"serverBaseUrl":"http://192.168.1.20:8080/app","apiKey":"k",
        "preferredAudioLanguage":"vie","preferredSubtitleLanguage":"vi","maxHeightHandheld":480,"maxHeightDocked":720})");
    CHECK(good.ok());
    CHECK(good.config.server.str() == "http://192.168.1.20:8080/app/");
    CHECK(good.config.apiKey == "k");
    CHECK(good.config.maxHeightHandheld == 480 && good.config.maxHeightDocked == 720);
    const auto minimal = parseConfig(R"({"serverBaseUrl":"http://h"})");
    CHECK(minimal.ok() && minimal.config.maxHeightHandheld == 720 && minimal.config.maxHeightDocked == 1080);

    CHECK(minimal.config.api == ServerApi::Personal);
    CHECK(parseConfig(R"({"serverBaseUrl":"http://h","serverApi":"backend"})").config.api == ServerApi::Backend);
    CHECK(rejects(R"({"serverBaseUrl":"http://h","serverApi":"x"})", "serverApi"));

    CHECK(rejects("", "not valid JSON"));
    CHECK(rejects("{\"serverBaseUrl\": \"http://h\",", "not valid JSON"));
    CHECK(rejects("[]", "one JSON object"));
    CHECK(rejects("{}", "serverBaseUrl"));
    CHECK(rejects(R"({"serverBaseUrl":5})", "serverBaseUrl must be text"));
    CHECK(rejects(R"({"serverBaseUrl":"192.168.1.20"})", "http://"));
    CHECK(rejects(R"({"serverBaseUrl":"http://h","autoUpdate":"no"})", "autoUpdate"));
    CHECK(parseConfig(R"({"serverBaseUrl":"http://h"})").config.autoUpdate);
    CHECK(!parseConfig(R"({"serverBaseUrl":"http://h","autoUpdate":false})").config.autoUpdate);
    CHECK(rejects(R"({"serverBaseUrl":"http://me:pw@h"})", "user name or password"));
    CHECK(rejects(R"({"serverBaseUrl":"http://h/?a=1"})", "query"));
    CHECK(rejects(R"({"serverBaseUrl":"http://h","apiKey":"a\r\nHost: x"})", "apiKey"));
    CHECK(rejects(R"({"serverBaseUrl":"http://h","preferredAudioLanguage":"Vietnamese"})", "preferredAudioLanguage"));
    CHECK(rejects(R"({"serverBaseUrl":"http://h","maxHeightDocked":"1080"})", "maxHeightDocked"));
    CHECK(rejects(R"({"serverBaseUrl":"http://h","maxHeightDocked":99999999999})", "maxHeightDocked"));
    CHECK(parseConfig(R"({"apiKey":1,"maxHeightDocked":0})").errors.size() == 3); // reports all at once
    CHECK(loadConfig("/nonexistent/config.json").errors.at(0).find("missing") != std::string::npos);
    CHECK(loadConfig("config/config.example.json").ok());
    // Settings
    const std::string path = "build/settings-test.json";
    std::remove(path.c_str());
    CHECK(loadSettings(path).subtitlePercent == 100);
    CHECK(loadSettings(path).dockedHeight == 1080);
    CHECK(saveSettings(path, {125, 0, 720}) && loadSettings(path).dockedHeight == 720);
    Settings loud;
    loud.boost = 14;
    CHECK(Settings{}.boost == 8 && saveSettings(path, loud) && loadSettings(path).boost == 14);
    CHECK(saveSettings(path, {125}) && loadSettings(path).subtitlePercent == 125);
    for (const char *damaged : {"", "{", "[]", "{\"subtitlePercent\": 9999}", "{\"subtitlePercent\": \"a\", \"dockedHeight\": \"720\"}"}) {
        std::FILE *file = std::fopen(path.c_str(), "wb");
        std::fputs(damaged, file);
        std::fclose(file);
        CHECK(loadSettings(path).subtitlePercent == 100);
    }
    // Languages and updates follow config.json until something else is chosen here
    Settings fromConfig;
    fromConfig.audioLanguage = "eng";
    fromConfig.subtitleLanguage = "vie";
    fromConfig.autoUpdate = false;
    auto chosen = fromConfig;
    chosen.audioLanguage = "";
    chosen.subtitles = false;
    CHECK(saveSettings(path, chosen, fromConfig));
    auto later = fromConfig;
    later.subtitleLanguage = "fra";
    later.autoUpdate = true;
    const auto read = loadSettings(path, later);
    CHECK(read.audioLanguage.empty() && !read.subtitles && read.subtitleLanguage == "fra" && read.autoUpdate);
    if (std::FILE *file = std::fopen(path.c_str(), "wb")) {
        std::fputs(R"({"audioLanguage":"English","subtitleLanguage":5,"autoUpdate":"no","subtitles":1})", file);
        std::fclose(file);
    }
    const auto bad = loadSettings(path, fromConfig);
    CHECK(bad.audioLanguage == "eng" && bad.subtitleLanguage == "vie" && !bad.autoUpdate && bad.subtitles);
    std::remove(path.c_str());
    CHECK(!saveSettings("build/none/x.json", {}));
    return report("config_url");
}
