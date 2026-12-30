#include "../src/core/update.hpp"

#include <cstdio>
#include <functional>

#include "check.hpp"

using namespace pp;

struct FakeHttp : IHttpClient {
    std::string body;
    long status = 200;
    HttpResponse get(const std::string &, const HttpHeaders &, const CancelFlag &) override { return {status, body}; }
};

static std::string read(const std::string &path) {
    std::string out;
    if (std::FILE *f = std::fopen(path.c_str(), "rb")) {
        for (int c; (c = std::fgetc(f)) != EOF;) out += char(c);
        std::fclose(f);
    }
    return out;
}
static void write(const std::string &path, const std::string &text) {
    std::FILE *f = std::fopen(path.c_str(), "wb");
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
}
static std::string hashOf(const std::string &text, size_t step) {
    Sha256 hash;
    for (size_t at = 0; at < text.size(); at += step) hash.add(text.data() + at, std::min(step, text.size() - at));
    return hash.hex();
}
static std::string errorOf(const std::function<void()> &f) {
    try {
        f();
    } catch (const ProviderError &e) {
        return e.what();
    }
    return "";
}

int main() {
    // The examples of FIPS 180-4, in pieces of several sizes
    const std::string million(1000000, 'a');
    for (const size_t step : {1, 63, 64, 1000}) {
        CHECK(hashOf("abc", step) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        CHECK(hashOf("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", step) ==
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
        CHECK(hashOf(million, step) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    }
    CHECK(hashOf("", 1) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

    CHECK(newerVersion("1.0.1", "1.0.0") && newerVersion("1.10.0", "1.9.9") && newerVersion("2.0.0", "1.99.99"));
    CHECK(!newerVersion("1.0.0", "1.0.0") && !newerVersion("1.0.0", "1.0.1") && !newerVersion("", "1.0.0"));
    for (const char *bad : {"2.0", "2.0.0-rc1", "2.0.0.0", "v2.0.0", "2..0", "2.0.x", " 2.0.0"}) CHECK(!newerVersion(bad, "1.0.0"));

    CHECK(plainNotes("### Added\r\n- **Bold** and `code`\n\n\n* [link](https://x/y) here\n#tag\n\n") ==
          "Added\n\xE2\x80\xA2 Bold and code\n\n\xE2\x80\xA2 link here\n#tag");
    CHECK(plainNotes("").empty() && plainNotes("[open").size() == 5);

    const std::string sum(64, 'a');
    auto reply = [&](const std::string &tag, const std::string &name, const std::string &digest, const std::string &url) {
        return "{\"tag_name\":\"" + tag + "\",\"body\":\"- New\",\"assets\":[{\"name\":\"other\"},{\"name\":\"" + name +
               "\",\"size\":5,\"digest\":\"" + digest + "\",\"browser_download_url\":\"" + url + "\"}]}";
    };
    const std::string url = "https://github.com/a/b/nxflix.nro";
    const auto release = releaseFrom(reply("v1.2.0", "nxflix.nro", "sha256:" + sum, url), "1.1.0");
    CHECK(release && release->version == "1.2.0" && release->url == url && release->sha256 == sum && release->size == 5);
    CHECK(!releaseFrom(reply("v1.2.0", "nxflix.nro", "sha256:" + sum, url), "1.2.0"));
    CHECK(!releaseFrom(reply("v1.2.0", "nxflix.elf", "sha256:" + sum, url), "1.1.0"));
    CHECK(!releaseFrom(reply("v1.2.0", "nxflix.nro", "", url), "1.1.0")); // nothing to check it with
    CHECK(!releaseFrom(reply("v1.2.0", "nxflix.nro", "sha256:" + sum, "https://evil/nxflix.nro"), "1.1.0"));
    CHECK(!releaseFrom("{\"tag_name\":\"v9.0.0\",\"assets\":null}", "1.0.0"));
    CHECK(!errorOf([] { releaseFrom("<html>", "1.0.0"); }).empty());

    // Download: complete and right, or nothing at all
    const std::string app = "build/test_update.nro", fresh = app + ".new";
    FakeHttp http;
    const CancelFlag go{false};
    std::atomic_int percent{0};
    http.body = "fresh";
    Release good{"1.2.0", "", url, hashOf("fresh", 5), 5};
    downloadRelease(http, good, fresh, percent, go);
    CHECK(read(fresh) == "fresh" && percent == 100);
    auto fails = [&](const Release &r, const char *why) {
        const auto error = errorOf([&] { downloadRelease(http, r, fresh, percent, go); });
        return error.find(why) != std::string::npos && read(fresh).empty();
    };
    auto wrong = good;
    wrong.sha256 = sum;
    CHECK(fails(wrong, "damaged"));
    http.body = "fres";
    CHECK(fails(good, "damaged"));
    http.body = "fresher";
    CHECK(fails(good, "larger"));
    http.body = "";
    http.status = 503;
    CHECK(fails(good, "503"));

    // Install: the old one is kept, and comes back if the new one is missing
    write(app, "old");
    CHECK(!installUpdate(fresh, app) && read(app) == "old");
    write(fresh, "fresh");
    CHECK(installUpdate(fresh, app) && read(app) == "fresh" && read(app + ".bak") == "old");
    write(fresh, "third");
    CHECK(installUpdate(fresh, app) && read(app) == "third" && read(app + ".bak") == "fresh");

    const std::string path = "build/test_update.json";
    CHECK(saveUpdateRecord(path, {"1.2.0", "Mới\n\"x\""}));
    const auto record = loadUpdateRecord(path);
    CHECK(record && record->version == "1.2.0" && record->notes == "Mới\n\"x\"");
    write(path, "{");
    CHECK(!loadUpdateRecord(path) && !loadUpdateRecord("build/none.json"));
    for (const auto &file : {app, app + ".bak", path}) std::remove(file.c_str());
    return report("update");
}
