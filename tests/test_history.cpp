#include <cstdio>

#include "../src/core/history.hpp"
#include "check.hpp"

using namespace pp;

int main() {
    History h;
    h.watched("m", {"", 5, 6000}, "");
    CHECK(!h.find("m", "")); // barely begun
    h.watched("m", {"", 1400, 6000}, "");
    CHECK(h.find("m", "") && h.find("m", "")->position == 1400);
    h.watched("m", {"", 3, 6000}, "");
    CHECK(h.find("m", "")->position == 1400); // a slip does not lose the place
    h.watched("m", {"", 1500, 0}, "");
    CHECK(h.find("m", "")->position == 1400); // the length is unknown
    h.watched("m", {"", 5770, 6000}, "");
    CHECK(!h.find("m", "")); // the credits

    h.watched("s", {"s1e1", 600, 2400}, "s1e2");
    h.watched("s", {"s1e2", 4, 2400}, "s1e3");
    CHECK(h.episodeOf("s") == "s1e2" && h.find("s", "s1e1")->position == 600 && !h.find("s", "s1e2"));
    h.watched("s", {"s1e2", 2390, 2400}, "s1e3");
    CHECK(h.episodeOf("s") == "s1e3" && h.find("s", "s1e1"));
    h.watched("one", {"s1e1", 2390, 2400}, "");
    CHECK(h.episodeOf("one").empty());

    const std::string path = "build/history-test.json";
    std::remove(path.c_str());
    CHECK(!History::load(path).find("s", "s1e1"));
    CHECK(h.save(path) && h.save(path)); // the second replaces the first
    CHECK(History::load(path).find("s", "s1e1")->position == 600 && History::load(path).episodeOf("s") == "s1e3");
    CHECK(std::rename(path.c_str(), (path + ".new").c_str()) == 0);
    CHECK(History::load(path).find("s", "s1e1")); // cut off before the rename

    for (int i = 0; i < 30; ++i) h.watched("t" + std::to_string(i), {"", 100, 6000}, "");
    CHECK(!h.find("s", "s1e1") && h.find("t0", "") && h.find("t29", "")); // 30 titles
    h.watched("t0", {"", 200, 6000}, "");
    h.watched("new", {"", 200, 6000}, "");
    CHECK(h.find("t0", "") && !h.find("t1", "")); // the least recent one goes

    for (const char *bad : {"", "{", "[]", R"({"titles":3})", R"({"titles":[1,{"id":2},{"id":"x","places":[4,{"position":"a"},{"position":9,"duration":3}]}]})"}) {
        std::FILE *file = std::fopen(path.c_str(), "wb");
        std::fputs(bad, file);
        std::fclose(file);
        std::remove((path + ".new").c_str());
        CHECK(!History::load(path).find("x", ""));
    }
    CHECK(!h.save("build/no-such-directory/h.json"));
    std::remove(path.c_str());
    return report("history");
}
