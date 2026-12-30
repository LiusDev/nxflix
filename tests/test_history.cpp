#include <cstdio>

#include <fstream>

#include "../src/core/history.hpp"
#include "../src/core/my_list.hpp"
#include "../src/core/settings.hpp"
#include "../src/core/catalog.hpp"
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

    // What to go on with
    MediaDetails show;
    show.summary.id = "s";
    show.summary.type = MediaType::Series;
    show.summary.title = "Đèn";
    show.summary.genres = {"Drama"};
    show.summary.score = 7.5;
    for (int i = 1; i <= 3; ++i) {
        Episode e;
        e.id = "s2e" + std::to_string(i);
        e.season = 2;
        e.number = i;
        show.episodes.push_back(e);
    }
    CHECK(episodeAfter(show, "s2e1")->id == "s2e2" && !episodeAfter(show, "s2e3") && !episodeAfter(show, "x"));
    History g;
    g.watched("s", {"s2e1", 600, 2400}, "s2e2");
    CHECK(g.going().empty() && g.undescribed().size() == 1); // no title to show yet
    CHECK(g.describe(show) && !g.describe(show) && g.undescribed().empty());
    CHECK(g.going().size() == 1 && g.going()[0].season == 2 && g.going()[0].number == 1 && g.going()[0].position == 600);
    g.watched("s", {"s2e1", 2390, 2400}, "s2e2");
    CHECK(g.going()[0].episode == "s2e2" && g.going()[0].number == 0 && g.going()[0].duration == 0); // not described yet
    CHECK(g.describe(show) && g.going()[0].number == 2);
    CHECK(g.save(path));
    const auto back = History::load(path).going();
    CHECK(back.size() == 1 && back[0].title.title == "Đèn" && back[0].title.genres == show.summary.genres &&
          back[0].title.type == MediaType::Series && back[0].title.score == 7.5 && back[0].season == 2 && back[0].number == 2);
    // Removed from the row, the place stays; watching brings it back
    g.watched("s", {"s2e2", 100, 2400}, "s2e3");
    g.hide("s");
    CHECK(g.going().empty() && g.find("s", "s2e2") && g.save(path) && History::load(path).going().empty());
    g.watched("s", {"s2e2", 200, 2400}, "s2e3");
    CHECK(g.going().size() == 1);
    // Seen to the end, though an earlier episode was left halfway
    g.watched("s", {"s2e3", 2399, 2400}, "");
    CHECK(g.going().empty() && g.find("s", "s2e2"));
    // A file from version 1.0
    std::ofstream(path) << R"({"titles":[{"id":"old","episode":"","places":[{"episode":"","position":50,"duration":100}]}]})";
    const auto old = History::load(path);
    CHECK(old.find("old", "")->position == 50 && old.going().empty() && old.undescribed().size() == 1);
    std::ofstream(path) << R"({"titles":[{"id":"a","episode":7,"about":{"id":"a","title":"A","year":"x","score":99,"nextAir":"1","genres":[1]},"season":-4},{"id":"b","about":[]}]})";
    CHECK(History::load(path).undescribed() == std::vector<std::string>{"b"});

    MyList list;
    MediaSummary film;
    film.title = "Film";
    for (int i = 0; i < 201; ++i) {
        film.id = std::to_string(i);
        list.toggle(film);
    }
    CHECK(list.titles().size() == MyList::maxTitles && list.titles()[0].id == "200" && !list.has("0"));
    list.toggle(film);
    CHECK(!list.has("200") && list.titles()[0].id == "199");
    film.id = "5";
    CHECK(!list.update(film));
    film.title = "New name";
    CHECK(list.update(film) && list.save(path));
    const auto loaded = MyList::load(path);
    CHECK(loaded.titles().size() == 199 && loaded.titles()[194].title == "New name");
    for (const char *bad : {"", "[]", R"({"titles":3})", R"({"titles":[1,{"id":"x"},{"title":"y"}]})"}) {
        std::ofstream(path) << bad;
        CHECK(MyList::load(path).titles().empty());
    }
    std::remove(path.c_str());

    Settings chosen;
    chosen.autoNext = false;
    CHECK(saveSettings(path, chosen) && !loadSettings(path).autoNext && loadSettings(path).replaySubtitles);
    std::remove(path.c_str());
    return report("history");
}
