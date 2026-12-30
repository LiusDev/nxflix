// How the app looks. What the buttons do is in app.cpp.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <utility>

#include "../core/catalog.hpp"
#include "app.hpp"
#include "ui_draw.hpp"

namespace pp {
namespace {

using State = PlaybackSession::State;
using namespace ui;

constexpr float cardWidth = 138, cardHeight = 207, cardStep = 154; // posters on a shelf
constexpr float gridStep = 169.6f, gridCard = 150, gridRow = 273;

std::string lasting(int seconds) {
    const int minutes = (seconds + 30) / 60;
    if (minutes < 60) return std::to_string(std::max(minutes, 1)) + "m";
    return std::to_string(minutes / 60) + "h" + (minutes % 60 ? " " + std::to_string(minutes % 60) + "m" : "");
}

std::string episodeName(int season, int number) { return "S" + std::to_string(season) + " E" + std::to_string(number); }

std::string episodeCount(const MediaSummary &title) {
    if (!title.episodes) return "Series";
    const auto count = std::to_string(title.episodes);
    if (title.episodesPlanned > title.episodes) return count + "/" + std::to_string(title.episodesPlanned) + " episodes";
    return count + (title.episodes == 1 ? " episode" : " episodes");
}

// "2027-10-10" to "10 Oct 2027". The provider has checked the form.
std::string dateText(const std::string &date) {
    static const char *const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const int month = std::atoi(date.substr(5, 2).c_str());
    if (month < 1 || month > 12) return date;
    return std::to_string(std::atoi(date.substr(8).c_str())) + " " + months[month - 1] + " " + date.substr(0, 4);
}

// Rating, year, length, country and labels, on one line.
void facts(const MediaSummary &title, int seconds, float x, float y) {
    if (title.score > 0) {
        char score[16];
        std::snprintf(score, sizeof score, "%.1f", title.score);
        x += text(Font::Body, x, y, color::gold, "\xE2\x98\x85 " + std::string(score)) + 18;
    }
    auto plain = [&](const std::string &s) {
        if (!s.empty()) x += text(Font::Body, x, y, color::text, s, 220) + 18;
    };
    if (title.year) plain(std::to_string(title.year));
    plain(title.type == MediaType::Series ? episodeCount(title) : seconds ? lasting(seconds) : "");
    plain(title.country);
    auto label = [&](const std::string &s) {
        if (s.empty()) return;
        const float w = textWidth(Font::Small, s) + 14;
        const float center = y + y - middle(Font::Body, y); // of the capitals beside it
        outline(x, center - 11.5f, w, 23, fade(color::white, 0.45f), 1, 4);
        text(Font::Small, x + 7, middle(Font::Small, center), color::text, s);
        x += w + 8;
    };
    label(title.quality);
    if (title.subtitled) label("SUB");
    if (title.dubbed) label("DUB");
}

std::string joined(const std::vector<std::string> &items, size_t most) {
    std::string out;
    for (size_t i = 0; i < items.size() && i < most; ++i) out += (i ? "  \xC2\xB7  " : "") + items[i];
    return out;
}

// Quiet colours, far apart for neighbouring numbers.
ImU32 tint(size_t number, float value) {
    float r, g, b;
    ImGui::ColorConvertHSVtoRGB(std::fmod(0.62f + float(number % 1000) * 0.618034f, 1.0f), 0.5f, value, r, g, b);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, 1));
}

float appearing(double now, double since, float seconds) { return ease(float(now - since) / seconds); }

void background() { rect(0, 0, width, height, color::background); }

void failure(const std::string &error, const char *retry) {
    paragraph(Font::Title, 290, 300, 700, 4, color::bad, error, true);
    centered(Font::Body, 640, 440, color::dim, retry);
}

} // namespace

void App::slide(float &value, float target) const {
    value += (target - value) * (1 - std::exp(-ImGui::GetIO().DeltaTime * 14));
    if (std::fabs(target - value) < 0.3f) value = target;
}

void drawConfigErrors(const std::string &path, const std::vector<std::string> &errors) {
    begin();
    background();
    logo(margin + 26, 76, 26, 1);
    text(Font::Huge, margin + 72, 48, color::white, "NXFlix cannot start");
    text(Font::Body, margin, 130, color::text, "Fix this file on the SD card, then start the app again:");
    text(Font::Body, margin, 160, color::dim, path);
    float y = 210;
    for (const auto &e : errors) y += paragraph(Font::Body, margin, y, width - 2 * margin, 4, color::bad, "- " + e) + 8;
    hints({{"+", "Exit"}});
}

// --- Start ---

// Leaves once the first screen can appear complete, or has taken too long.
bool App::splashDone() {
    if (splashSince_ < 0) splashSince_ = now_;
    if (!images_) return true;
    if (homeSince_ < 0) return false;
    float ready = 0, count = 0;
    if (!home_.sections.empty()) {
        // Ask for the pictures of that screen, most visible first.
        const auto &items = home_.sections[0].items;
        auto want = [&](ImageKind kind, const std::string &url) {
            const auto picture = images_->get(kind, url);
            ++count;
            if (picture.texture || picture.failed) ++ready;
        };
        if (!items.empty()) want(ImageKind::Backdrop, items[0].backdrop);
        for (size_t i = 0; i < items.size() && i < 8; ++i) want(ImageKind::Poster, items[i].poster);
    }
    const float part = count > 0 ? ready / count : 1;
    slide(splashBar_, 100 * (0.4f + 0.6f * part));
    if (!homeError_.empty()) return true;
    return now_ - splashSince_ > 1.5 && (part >= 1 || now_ - homeSince_ > 6);
}

void App::drawSplash() {
    background();
    const float t = float(now_ - splashSince_);
    // While waiting, the mark breathes.
    const float breath = t > 1.6f ? 1 + 0.03f * std::sin((t - 1.6f) * 3.2f) : 1;
    const float word = ease((t - 0.75f) / 0.6f);
    for (int i = 0; i < 8; ++i) circle(640, 300, 40.0f + 34.0f * float(i), fade(color::violet, 0.016f * word));
    logo(640, 300, 92 * breath, t / 1.25f);
    centered(Font::Huge, 640, 392 + 22 * (1 - word), fade(color::white, word), "NXFlix");
    if (homeSince_ < 0) slide(splashBar_, 100 * 0.4f * ease(t / 5)); // the catalog's size is not known
    const float bar = ease((t - 1.2f) / 0.5f);
    rect(540, 480, 200, 4, fade(color::white, 0.14f * bar), 2);
    if (splashBar_ > 2) rect(540, 480, 2 * std::min(splashBar_, 100.0f), 4, fade(color::coral, bar), 2);
}

// --- Browsing ---

void App::drawBackdrop(const MediaSummary *title, float x, float y, float w, float h, float end, float strength) {
    const std::string wanted = title && images_ ? title->backdrop : "";
    if (wanted != backdropWanted_) {
        backdropWanted_ = wanted;
        backdropWantedSince_ = now_;
    }
    if (backdropWanted_ != backdrop_ && now_ - backdropWantedSince_ > (backdrop_.empty() ? 0 : 0.18)) {
        const auto picture = images_ ? images_->get(ImageKind::Backdrop, backdropWanted_) : ImageCache::Picture{};
        if (picture.texture || picture.failed || backdropWanted_.empty()) {
            backdropBefore_ = backdrop_;
            backdrop_ = backdropWanted_;
            backdropSince_ = now_;
        }
    }
    const float shown = std::clamp(float(now_ - backdropSince_) / 0.35f, 0.0f, 1.0f);
    auto layer = [&](const std::string &url, float alpha) {
        if (url.empty() || !images_) return;
        if (const auto picture = images_->get(ImageKind::Backdrop, url); picture.texture)
            image(picture.texture, x, y, w, h, alpha * strength);
    };
    if (shown < 1) layer(backdropBefore_, backdrop_.empty() ? 1 - shown : 1);
    layer(backdrop_, shown);
    // Melt into the background at the left and the bottom, for the text.
    const ImU32 solid = color::background, clear = fade(solid, 0);
    gradientX(x - 1, y, w * 0.62f, h, solid, clear);
    gradientY(x - 1, y + end * 0.45f, w + 2, end * 0.55f, clear, solid);
    rect(x - 1, y + end, w + 2, h - end + 1, solid);
    gradientY(x - 1, y, w + 2, 110, fade(solid, 0.75f), clear);
}

void App::drawCard(const MediaSummary &title, float x, float y, float w, bool focused, const History::Going *going) {
    const float h = w * 1.5f, grow = focused ? w * 0.035f : 0;
    const float left = x - grow, top = y - grow * 1.5f, cw = w + 2 * grow, ch = h + 3 * grow;
    const auto picture = images_ ? images_->get(ImageKind::Poster, title.poster) : ImageCache::Picture{nullptr, 0, true};
    const float shown = picture.texture ? appearing(now_, picture.since, 0.3f) : 0;
    if (shown < 1) {
        rect(left, top, cw, ch, picture.failed ? tint(std::hash<std::string>{}(title.id), 0.32f) : color::panel, 8);
        if (picture.failed) paragraph(Font::Body, left + 10, top + ch * 0.36f, cw - 20, 4, color::text, title.title, true);
    }
    if (picture.texture) image(picture.texture, left, top, cw, ch, shown, 8);
    if (going) { // how far, and in which episode
        gradientY(left, top + ch - 70, cw, 62, fade(color::background, 0), fade(color::background, 0.85f));
        rect(left, top + ch - 8.5f, cw, 8.5f, fade(color::background, 0.85f), 8);
        if (going->number || going->season)
            text(Font::Small, left + 10, top + ch - 39, color::white, episodeName(going->season, going->number));
        if (going->duration > 0) {
            rect(left + 10, top + ch - 14, cw - 20, 4, fade(color::white, 0.35f), 2);
            rect(left + 10, top + ch - 14, std::max(4.0f, (cw - 20) * float(going->position / going->duration)), 4, color::coral, 2);
        }
    }
    if (focused) outline(left - 3, top - 3, cw + 6, ch + 6, color::white, 3, 11);
    text(Font::Small, x, y + h + 10 + 1.5f * grow, focused ? color::white : color::dim, title.title, w);
}

void App::drawShelf(const std::string &heading, const std::vector<MediaSummary> &items, Shelf &shelf, float y,
                    bool focused, bool ranked, const std::vector<History::Going> *going) {
    text(Font::Title, margin, y, focused ? color::white : color::dim, heading);
    // Scroll only as far as needed to keep the focus and its neighbour in view.
    const float inset = ranked ? 92 : 0, step = cardStep + inset; // room for the number
    const float room = width - 2 * margin - cardWidth - inset - 40;
    const float at = float(shelf.focus) * step;
    const float last = std::max(0.0f, float(items.size()) * step - (width - 2 * margin));
    const float target = std::clamp(shelf.scroll, at - room, std::max(at - (shelf.focus ? 40.0f : 0.0f), 0.0f));
    slide(shelf.scroll, std::clamp(target, 0.0f, last));
    if (images_ && focused && !items.empty()) images_->get(ImageKind::Poster, items[size_t(shelf.focus)].poster); // first
    for (int pass = 0; pass < 2; ++pass) // the focused one on top
        for (size_t i = 0; i < items.size(); ++i) {
            const float x = margin + float(i) * step - shelf.scroll + inset;
            const bool chosen = focused && int(i) == shelf.focus;
            if (chosen != (pass == 1) || x < -cardWidth || x - inset > width) continue;
            if (ranked) { // partly behind the poster
                const auto rank = std::to_string(i + 1);
                float left = x - textWidth(Font::Rank, rank) + (rank.size() > 1 ? 40.0f : i ? 12.0f : -2.0f);
                for (const char digit : rank)
                    left += text(Font::Rank, left, middle(Font::Rank, y + 42 + cardHeight - 62),
                                 chosen ? color::text : IM_COL32(74, 79, 104, 255), std::string(1, digit)) - 16;
            }
            drawCard(items[i], x, y + 42, cardWidth, chosen, going ? &(*going)[i] : nullptr);
        }
    // Fetch the next ones ahead of the focus.
    if (images_ && focused)
        for (size_t i = size_t(shelf.focus) + 1; i < items.size() && i < size_t(shelf.focus) + 13; ++i)
            images_->get(ImageKind::Poster, items[i].poster);
}

void App::drawTopBar() {
    logo(margin + 14, 40, 14, 1);
    float x = margin + 38 + text(Font::Title, margin + 38, middle(Font::Title, 40), color::white, "NXFlix") + 40;
    if (provider_.hasCatalog()) {
        x += key(x, 40, "L", 0.55f) + 14;
        static const char *const names[] = {"Home", "Movies", "Series", "Genres"};
        for (int i = 0; i < 4; ++i) {
            const bool shown = int(tab_) == i && !resultsOpen_ && !searchOpen_;
            const float w = textWidth(Font::Body, names[i]);
            if (shown && barFocused_) rect(x, 24, w + 28, 32, color::white, 16);
            else if (shown) rect(x, 24, w + 28, 32, fade(color::white, 0.16f), 16);
            text(Font::Body, x + 14, middle(Font::Body, 40), shown && barFocused_ ? color::background : shown ? color::white : color::dim, names[i]);
            x += w + 34;
        }
        key(x + 6, 40, "R", 0.55f);
    }
    float right = width - margin;
    for (const auto &[button, label] : {std::pair{"+", "Exit"}, std::pair{"-", "Settings"}, std::pair{"Y", "Search"}, std::pair{"X", "More"}}) {
        right -= textWidth(Font::Body, label);
        text(Font::Body, right, middle(Font::Body, 40), color::text, label);
        key(right - 31, 40, button);
        right -= 31 + 24;
    }
}

void App::drawBrowsing() {
    background();
    if (settingsOpen_) return drawSettings();
    if (auto *shown = grid()) drawGrid(*shown);
    else if (searchOpen_) drawSearch();
    else if (tab_ == Tab::Genres) drawGenres();
    else drawHome();
    drawTopBar();
    // The splash gives way to the first screen.
    if (const float left = 1 - appearing(now_, splashEnded_, 0.45f); left > 0)
        rect(0, 0, width, height, fade(color::background, left));
}

void App::drawHome() {
    const bool busy = homeJob_.running();
    const auto *sections = &home_.sections;
    const MediaSummary *focus = nullptr;
    if (!sections->empty()) {
        const auto &items = (*sections)[size_t(homeRow_)].items;
        if (!items.empty()) focus = &items[size_t(homeShelves_[size_t(homeRow_)].focus)];
    }
    drawBackdrop(focus, 380, 0, 900, 506, 400, 1);
    if (!homeError_.empty() && !busy) {
        failure(homeError_, "Trying again every 10 seconds. Press X to try now.");
    } else if (sections->empty()) {
        if (busy) spinner(640, 340, 24, now_);
        else centered(Font::Title, 640, 330, color::dim, "The server's catalog is empty.");
    } else {
        if (focus) {
            const float size = textWidth(Font::Huge, focus->title) > 640 ? 34.0f : 42.0f;
            float y = 104;
            if (size < 42) y += paragraph(Font::Title, margin, y, 600, 2, color::white, focus->title) + 6;
            else y += paragraph(Font::Huge, margin, y, 660, 1, color::white, focus->title) + 6;
            facts(*focus, 0, margin, y);
            y += 36;
            if (!focus->genres.empty()) {
                text(Font::Body, margin, y, color::dim, joined(focus->genres, 3), 560);
                y += 34;
            }
            if (const auto *going = goingInFocus()) { // what A does
                float x = margin + key(margin, y + 14, "A") + 8;
                std::string line = going->position > 0 ? "Resume" : "Play";
                if (going->number || going->season) line += "  " + episodeName(going->season, going->number);
                x += text(Font::Body, x, middle(Font::Body, y + 14), color::white, line) + 18;
                if (going->duration > 0)
                    text(Font::Body, x, middle(Font::Body, y + 14), color::dim, lasting(int(going->duration - going->position)) + " left");
                y += 40;
                paragraph(Font::Body, margin, y, 560, 3, color::text, focus->overview);
            } else {
                paragraph(Font::Body, margin, y, 560, 4, color::text, focus->overview);
            }
        }
        slide(homeScroll_, float(homeRow_) * shelfHeight);
        clip(0, 380, width, height - 380);
        for (size_t i = 0; i < sections->size(); ++i) {
            const float y = 388 + float(i) * shelfHeight - homeScroll_;
            if (y > height || y < 380 - shelfHeight) continue;
            drawShelf((*sections)[i].title, (*sections)[i].items, homeShelves_[i], y, int(i) == homeRow_ && !barFocused_,
                      (*sections)[i].ranked, (*sections)[i].own == HomeSection::Own::Continue ? &going_ : nullptr);
        }
        unclip();
        // Pictures of the next row, before it is needed
        if (images_ && size_t(homeRow_) + 1 < sections->size()) {
            const auto &next = (*sections)[size_t(homeRow_) + 1].items;
            for (size_t i = 0; i < next.size() && i < 8; ++i) images_->get(ImageKind::Poster, next[i].poster);
        }
        if (busy) spinner(width - margin - 12, 100, 11, now_);
    }
}

void App::drawGrid(Grid &grid) {
    const float top = 150;
    const int row = grid.focus / 7, rows = (int(grid.items.size()) + 6) / 7;
    slide(grid.scroll, std::max(0.0f, std::min(float(row) * gridRow, float(rows) * gridRow - 2 * gridRow + 20)));
    if (images_ && !grid.items.empty()) images_->get(ImageKind::Poster, grid.items[size_t(grid.focus)].poster); // first
    clip(0, 128, width, height - 128);
    for (int pass = 0; pass < 2; ++pass)
        for (size_t i = 0; i < grid.items.size(); ++i) {
            const float y = top + float(i / 7) * gridRow - grid.scroll;
            const bool chosen = int(i) == grid.focus && !barFocused_;
            if (chosen != (pass == 1) || y > height || y < -gridRow) continue;
            drawCard(grid.items[i], margin + float(i % 7) * gridStep, y, gridCard, chosen);
        }
    unclip();
    if (images_) // the row below
        for (size_t i = size_t(row + 2) * 7; i < grid.items.size() && i < size_t(row + 4) * 7; ++i)
            images_->get(ImageKind::Poster, grid.items[i].poster);
    text(Font::Title, margin, 84, color::white, grid.title, 900);
    if (!grid.error.empty() && grid.items.empty()) failure(grid.error, "Press X to try again.");
    else if (grid.job.running() && grid.items.empty()) spinner(640, 360, 24, now_);
    else if (grid.job.running()) spinner(width - margin - 12, 98, 11, now_);
    else if (grid.items.empty()) centered(Font::Title, 640, 340, color::dim, "Nothing found.");
}

void App::drawGenres() {
    text(Font::Title, margin, 84, color::white, "Genres");
    if (genres_.empty()) {
        if (homeJob_.running()) spinner(640, 360, 24, now_);
        else centered(Font::Title, 640, 340, color::dim, "The server lists no genres.");
        return;
    }
    constexpr float w = 278, h = 156, step = h + 18;
    const int rows = (int(genres_.size()) + 3) / 4;
    slide(genreScroll_, std::clamp(float(genreFocus_ / 4 - 1) * step, 0.0f, std::max(0.0f, float(rows) * step - 570)));
    clip(0, 124, width, height - 124);
    for (size_t i = 0; i < genres_.size(); ++i) {
        const float x = margin + float(i % 4) * (w + 18.6f), y = 134 + float(i / 4) * step - genreScroll_;
        if (y > height || y < 124 - step) continue;
        const auto &genre = genres_[i];
        const bool chosen = int(i) == genreFocus_ && !barFocused_;
        const auto picture = images_ ? images_->get(ImageKind::Still, genre.image) : ImageCache::Picture{nullptr, 0, true};
        const float shown = picture.texture ? appearing(now_, picture.since, 0.3f) : 0;
        if (shown < 1) rect(x, y, w, h, tint(i, 0.45f), 10);
        if (picture.texture) {
            image(picture.texture, x, y, w, h, shown, 10);
            rect(x, y, w, h, fade(color::background, (chosen ? 0.35f : 0.55f) * shown), 10);
        }
        const float lines = textWidth(Font::Title, genre.name) > w - 36 ? 2 : 1;
        const float top = y + h - 14 - lines * lineHeight(Font::Title) - (genre.count ? lineHeight(Font::Small) : 0);
        paragraph(Font::Title, x + 18, top, w - 36, 2, color::white, genre.name);
        if (genre.count)
            text(Font::Small, x + 18, y + h - 12 - lineHeight(Font::Small), color::text,
                 std::to_string(genre.count) + (genre.count == 1 ? " title" : " titles"));
        if (chosen) outline(x - 4, y - 4, w + 8, h + 8, color::white, 3, 13);
    }
    unclip();
}

void App::drawSettings() {
    constexpr float left = 200, w = width - 2 * left, line = 51;
    text(Font::Huge, left, 40, color::white, "Settings");
    const auto lines = settings();
    float y = 108;
    for (size_t i = 0; i < lines.size(); ++i, y += line) {
        const auto &setting = lines[i];
        const bool focused = int(i) == settingFocus_;
        const float middleY = y + (line - 8) / 2;
        const ImU32 ink = focused ? color::background : color::white;
        rect(left, y, w, line - 8, focused ? color::white : fade(color::white, 0.07f), 10);
        text(Font::Body, left + 24, middle(Font::Body, middleY), ink, setting.label);
        float right = left + w - 24;
        if (focused && setting.change) {
            right -= textWidth(Font::Body, "\xE2\x86\x92");
            text(Font::Body, right, middle(Font::Body, middleY), ink, "\xE2\x86\x92");
            right -= 12;
        }
        right -= textWidth(Font::Body, setting.value);
        text(Font::Body, right, middle(Font::Body, middleY), focused ? ink : color::dim, setting.value);
        if (focused && setting.change)
            text(Font::Body, right - 12 - textWidth(Font::Body, "\xE2\x86\x90"), middle(Font::Body, middleY), ink, "\xE2\x86\x90");
    }
    const auto &now = lines[size_t(std::clamp(settingFocus_, 0, int(lines.size()) - 1))];
    paragraph(Font::Body, left + 24, y + 14, w - 48, 2, color::dim, now.help);
    if (now.change) hints({{"\xE2\x86\x90 \xE2\x86\x92", "Change"}, {"B", "Back"}});
    else if (now.press) hints({{"A", "Check"}, {"B", "Back"}});
    else hints({{"B", "Back"}});
}

void App::drawSearch() {
    constexpr float cell = 62, line = 52, keyHeight = 46, left = 500, step = 148;
    text(Font::Title, margin, 84, color::white, "Search");
    rect(margin, 124, 6 * cell - 6, 50, color::panel, 8);
    const float caret = searchText_.empty() ? 0 : textWidth(Font::Title, searchText_);
    clip(margin + 14, 124, 6 * cell - 34, 50);
    const float start = margin + 16 - std::max(0.0f, caret - (6 * cell - 44)); // the end stays in view
    if (searchText_.empty()) text(Font::Body, start + 8, middle(Font::Body, 149), color::dim, "Title, accents not needed");
    else text(Font::Title, start, middle(Font::Title, 149), color::white, searchText_);
    if (std::fmod(now_ - searchChanged_, 1.0) < 0.6) rect(start + caret + 2, 136, 2, 26, color::coral);
    unclip();
    for (int i = 0; i < letters + 3; ++i) {
        const bool letter = i < letters;
        const float x = margin + (letter ? float(i % 6) * cell : float(i - letters) * 2 * cell),
                    y = 188 + float(letter ? i / 6 : letters / 6) * line, w = (letter ? cell : 2 * cell) - 6;
        const bool chosen = i == searchKey_ && !onSuggestions_;
        rect(x, y, w, keyHeight, chosen ? color::white : color::panel, 8);
        static const char *const names[] = {"Space", "Delete", "Show all"};
        const auto name = letter ? std::string(1, char(std::toupper(letterOf(i)))) : names[i - letters];
        const auto font = letter ? Font::Title : Font::Body;
        centered(font, x + w / 2, middle(font, y + keyHeight / 2), chosen ? color::background : color::text, name);
    }

    const float middleX = left + (width - margin - left) / 2;
    if (!suggestError_.empty()) paragraph(Font::Body, left, 300, width - margin - left, 4, color::bad, suggestError_, true);
    else if (searchText_.size() < 2) centered(Font::Body, middleX, 340, color::dim, "Type at least two letters.");
    else if (suggestions_.empty() && (suggestJob_.running() || suggestedFor_ != searchText_)) spinner(middleX, 350, 22, now_);
    else if (suggestions_.empty()) centered(Font::Title, middleX, 335, color::dim, "Nothing found.");
    for (int pass = 0; pass < 2; ++pass)
        for (size_t i = 0; i < suggestions_.size() && i < 10; ++i) {
            const bool chosen = onSuggestions_ && int(i) == suggestionFocus_;
            if (chosen == (pass == 1)) drawCard(suggestions_[i], left + float(i % 5) * step, 124 + float(i / 5) * 266, 132, chosen);
        }
    hints({{"A", onSuggestions_ ? "Open" : "Type"}, {"X", "Delete"}, {"Y", "Keyboard"}, {"B", "Close"}});
}

// What X offers for the title in focus.
void App::drawMenu() {
    constexpr float w = 460, line = 46, x = (width - w) / 2;
    const float h = 92 + float(menu_->lines.size()) * line + 50, y = (height - h) / 2;
    rect(0, 0, width, height, fade(color::background, 0.75f));
    rect(x, y, w, h, color::panel, 16);
    text(Font::Title, x + 32, y + 28, color::white, menu_->title.title, w - 64);
    for (size_t i = 0; i < menu_->lines.size(); ++i) {
        const float top = y + 78 + float(i) * line;
        const bool focused = int(i) == menu_->focus;
        if (focused) rect(x + 18, top, w - 36, line - 4, color::white, 8);
        text(Font::Body, x + 32, middle(Font::Body, top + (line - 4) / 2), focused ? color::background : color::text, menu_->lines[i].label);
    }
    float hint = x + 32;
    hint += key(hint, y + h - 32, "A") + 8;
    hint += text(Font::Small, hint, middle(Font::Small, y + h - 32), color::text, "Choose") + 24;
    hint += key(hint, y + h - 32, "B") + 8;
    text(Font::Small, hint, middle(Font::Small, y + h - 32), color::text, "Close");
}

// --- One title ---

void App::drawDetails() {
    auto &details = opened_.back();
    const auto &media = details.media;
    const auto rows = detailRows(details);
    const bool series = media.summary.type == MediaType::Series;
    const auto seasons = seasonsOf(media);
    const auto focused = [&](DetailRow row) {
        return !rows.empty() && rows[size_t(std::min(details.row, int(rows.size()) - 1))] == row;
    };
    background();
    drawBackdrop(&media.summary, 240, 0, 1040, 585, 585, 1 - std::min(details.scroll / 300, 1.0f) * 0.75f);

    float y = 104 - details.scroll;
    const bool longTitle = textWidth(Font::Huge, media.summary.title) > 760;
    y += paragraph(Font::Huge, margin, y, 760, longTitle ? 2 : 1, color::white, media.summary.title) + 8;
    facts(media.summary, media.durationSeconds, margin, y);
    y += 36;
    if (!media.summary.genres.empty()) {
        text(Font::Body, margin, y, color::dim, joined(media.summary.genres, 4), 640);
        y += 34;
    }
    if (series && !media.summary.nextAir.empty()) {
        text(Font::Body, margin, y, color::gold, "Next episode " + dateText(media.summary.nextAir));
        y += 34;
    }
    const auto &overview = media.description.empty() ? media.summary.overview : media.description;
    y += paragraph(Font::Body, margin, y, 620, longTitle ? 3 : 5, color::text, overview) + 22;
    const float content = y + details.scroll;
    float reach = 0; // how far down the focused row goes, unscrolled

    if (!details.error.empty()) {
        paragraph(Font::Body, margin, y, 700, 3, color::bad, details.error);
        text(Font::Body, margin, y + 80, color::dim, "Press X to try again.");
    } else if (!details.loaded) {
        spinner(margin + 22, y + 24, 16, now_);
    }
    for (const auto row : rows) {
        if (row == DetailRow::Play) {
            const bool playable = canPlay(details);
            const auto id = episodeToPlay(details);
            const auto *place = playable ? placeOf(id) : nullptr;
            const bool onList = focused(row) && (details.button == 1 || !playable), onPlay = focused(row) && !onList;
            std::string label = place ? "Resume" : "Play";
            const auto episode = findEpisode(media, id);
            if (episode) label += "  " + episodeName(episode->season, episode->number);
            float x = margin;
            if (playable) {
                const float w = textWidth(Font::Title, label) + 74;
                const ImU32 ink = onPlay ? color::background : color::white;
                rect(x, y, w, 48, onPlay ? color::white : fade(color::white, 0.18f), 8);
                playSign(x + 28, y + 24, 17, ink);
                text(Font::Title, x + 50, middle(Font::Title, y + 24), ink, label);
                x += w + 12;
            }
            const bool listed = list_.has(media.summary.id);
            const std::string list = listed ? "On my list" : "My list";
            const float w = textWidth(Font::Title, list) + 66;
            const ImU32 ink = onList ? color::background : color::white;
            rect(x, y, w, 48, onList ? color::white : fade(color::white, 0.18f), 8);
            listSign(x + 28, y + 24, 16, listed, ink);
            text(Font::Title, x + 46, middle(Font::Title, y + 24), ink, list);
            x += w;
            if (place) {
                x += 22;
                rect(x, y + 22, 150, 4, fade(color::white, 0.25f), 2);
                rect(x, y + 22, std::max(4.0f, 150 * float(place->position / place->duration)), 4, color::coral, 2);
                x += 164;
                x += text(Font::Body, x, middle(Font::Body, y + 24), color::text,
                          lasting(int(place->duration - place->position)) + " left") + 26;
                if (focused(row)) {
                    x += key(x, y + 24, "X") + 8;
                    text(Font::Body, x, middle(Font::Body, y + 24), color::text, "Start over");
                }
            }
            y += 74;
        } else if (row == DetailRow::Seasons) {
            float x = margin;
            // Many seasons scroll sideways with the choice.
            const float offset = std::max(0.0f, float(details.season - 7) * 128);
            for (size_t i = 0; i < seasons.size(); ++i) {
                const auto name = "Season " + std::to_string(seasons[i]);
                const bool chosen = int(i) == details.season;
                const float left = x - offset, w = textWidth(Font::Body, name) + 28;
                rect(left, y, w, 34, chosen ? (focused(row) ? color::white : fade(color::white, 0.22f)) : fade(color::panel, 0.9f), 17);
                text(Font::Body, left + 14, middle(Font::Body, y + 17), chosen && focused(row) ? color::background : chosen ? color::white : color::dim, name);
                x += w + 10;
            }
            y += 54;
        } else if (row == DetailRow::Episodes) {
            if (seasons.size() < 2) {
                text(Font::Title, margin, y, focused(row) ? color::white : color::dim, "Episodes");
                y += 40;
            }
            drawEpisodes(details, episodesOf(media, seasons[size_t(details.season)]), y, focused(row));
        } else {
            drawShelf("More like this", media.related, details.related, y, focused(row));
            y += shelfHeight;
        }
        if (focused(row)) reach = y + details.scroll;
    }
    if (details.loaded && series && media.episodes.empty() && y < height)
        text(Font::Body, margin, content - details.scroll - 4, color::dim,
             media.related.empty() ? "This series has no episodes yet." : "");
    slide(details.scroll, std::max(0.0f, reach - 700));
    // Whatever scrolls up passes under this.
    if (details.scroll > 1) gradientY(0, 0, width, 70, color::background, fade(color::background, 0));
}

void App::drawEpisodes(Details &details, const Episodes &episodes, float &y, bool focused) {
    constexpr float w = 250, h = 141, step = 266;
    auto &shelf = details.episodes;
    const float at = float(shelf.focus) * step, last = std::max(0.0f, float(episodes.size()) * step - 1168);
    slide(shelf.scroll, std::clamp(std::clamp(shelf.scroll, at - 860, std::max(at - 40, 0.0f)), 0.0f, last));
    // A small label on the picture
    auto label = [&](float x, float center, const std::string &s, bool fromRight) {
        const float lw = textWidth(Font::Small, s) + 14;
        if (fromRight) x -= lw;
        rect(x, center - 11, lw, 22, fade(color::background, 0.78f), 5);
        text(Font::Small, x + 7, middle(Font::Small, center), color::white, s);
    };
    bool described = false;
    for (size_t i = 0; i < episodes.size(); ++i) {
        const auto &e = episodes[i];
        described = described || !e.overview.empty() || e.score > 0 || !e.airDate.empty();
        const float x = margin + float(i) * step - shelf.scroll;
        if (x < -w || x > width + step) continue; // the next picture is fetched early
        const bool chosen = focused && int(i) == shelf.focus;
        const auto picture = images_ ? images_->get(ImageKind::Still, e.still) : ImageCache::Picture{nullptr, 0, true};
        const float shown = picture.texture ? appearing(now_, picture.since, 0.3f) : 0;
        if (shown < 1) {
            rect(x, y, w, h, chosen ? color::raised : color::panel, 10);
            if (picture.failed) playSign(x + w / 2, y + h / 2, 26, fade(color::white, 0.35f));
        }
        if (picture.texture) image(picture.texture, x, y, w, h, shown, 10);
        label(x + 10, y + 21, "E" + std::to_string(e.number), false);
        const bool playing = session_.state() == State::Playing && e.id == place_.episode;
        if (playing) label(x + w - 10, y + 21, "Playing", true);
        if (e.durationSeconds) label(x + w - 10, y + h - 21, lasting(e.durationSeconds), true);
        if (const auto *place = placeOf(e.id)) {
            rect(x + 10, y + h - 8, w - 20, 4, fade(color::white, 0.35f), 2);
            rect(x + 10, y + h - 8, std::max(4.0f, (w - 20) * float(place->position / place->duration)), 4, color::coral, 2);
        }
        if (chosen) outline(x - 3, y - 3, w + 6, h + 6, color::white, 3, 12);
        text(Font::Small, x, y + h + 9, chosen ? color::white : color::dim,
             e.title.empty() ? "Episode " + std::to_string(e.number) : e.title, w);
    }
    y += h + 38;
    if (!described) {
        y += 12;
        return;
    }
    if (const auto &e = episodes[size_t(std::min(shelf.focus, int(episodes.size()) - 1))]; focused) {
        float x = margin;
        if (e.score > 0) {
            char score[16];
            std::snprintf(score, sizeof score, "%.1f", e.score);
            x += text(Font::Small, x, y, color::gold, "\xE2\x98\x85 " + std::string(score)) + 16;
        }
        if (!e.airDate.empty()) text(Font::Small, x, y, color::dim, dateText(e.airDate));
        paragraph(Font::Small, margin, y + (x > margin || !e.airDate.empty() ? 23.0f : 0.0f), 860, 2, color::text, e.overview);
    }
    y += 78;
}

// --- Playback ---

void App::drawNews() {
    constexpr float w = 820, h = 540, x = (width - w) / 2, y = (height - h) / 2, inside = x + 44, top = y + 104, room = h - 180;
    rect(0, 0, width, height, fade(color::background, 0.8f));
    rect(x, y, w, h, color::panel, 16);
    text(Font::Title, inside, y + 30, color::white, "Updated to " + hooks_.news->version);
    text(Font::Body, inside, y + 66, color::dim, "What's new");
    clip(x, top, w, room);
    float at = top - newsScroll_;
    const auto &notes = hooks_.news->notes;
    if (notes.empty()) text(Font::Body, inside, at, color::text, "This release has no notes.");
    for (size_t pos = 0; pos < notes.size();) {
        const auto end = std::min(notes.find('\n', pos), notes.size());
        const auto line = notes.substr(pos, end - pos);
        pos = end + 1;
        at += line.empty() ? 12 : paragraph(Font::Body, inside, at, w - 100, 40, color::text, line) + 6;
    }
    unclip();
    newsRoom_ = std::max(at + newsScroll_ - top - room, 0.0f);
    if (newsRoom_ > 0) { // how far down
        const float bar = room * room / (room + newsRoom_);
        rect(x + w - 20, top + (room - bar) * newsScroll_ / newsRoom_, 4, bar, fade(color::white, 0.35f), 2);
    }
    const float line = y + h - 38;
    float hint = inside + key(inside, line, "A") + 8;
    hint += text(Font::Body, hint, middle(Font::Body, line), color::text, "Close") + 28;
    if (newsRoom_ > 0) {
        hint += key(hint, line, "\xE2\x86\x91 \xE2\x86\x93") + 8;
        text(Font::Body, hint, middle(Font::Body, line), color::text, "Scroll");
    }
}

void App::drawUpdate() {
    constexpr float w = 640, h = 230, x = (width - w) / 2, y = (height - h) / 2, inside = x + 44;
    rect(0, 0, width, height, fade(color::background, 0.8f));
    rect(x, y, w, h, color::panel, 16);
    const bool failed = !updateError_.empty();
    text(Font::Title, inside, y + 30, color::white, (failed ? "Could not update to " : "Updating to ") + release_->version);
    if (failed) {
        paragraph(Font::Body, inside, y + 76, w - 88, 3, color::bad, updateError_);
    } else {
        const int percent = updateReady_ ? 100 : updatePercent_.load();
        text(Font::Body, inside, y + 72, color::dim, updateReady_ ? "Restarting" : "NXFlix restarts by itself when this is done.");
        rect(inside, y + 122, w - 88, 8, fade(color::white, 0.2f), 4);
        if (percent > 1) rect(inside, y + 122, (w - 88) * float(percent) / 100, 8, color::coral, 4);
        const auto label = std::to_string(percent) + "%";
        text(Font::Body, x + w - 44 - textWidth(Font::Body, label), y + 140, color::text, label);
    }
    const float line = y + h - 38;
    float hint = inside;
    if (failed) {
        hint += key(hint, line, "A") + 8;
        hint += text(Font::Body, hint, middle(Font::Body, line), color::text, "Try again") + 28;
    }
    hint += key(hint, line, "B") + 8;
    text(Font::Body, hint, middle(Font::Body, line), color::text, "Later");
}

void App::drawOpening() {
    background();
    // Only a picture that is already here; the network is the player's now.
    if (!opened_.empty() && images_)
        if (const auto picture = images_->get(ImageKind::Backdrop, opened_.back().media.summary.backdrop); picture.texture) {
            image(picture.texture, 0, 0, width, height, 0.32f);
            gradientY(0, 300, width, 421, fade(color::background, 0), color::background);
        }
    const auto &title = opened_.back().media.summary.title;
    if (session_.state() == State::Failed) {
        centered(Font::Title, 640, 230, color::white, title, 900);
        failure(session_.error(), "Press B to go back.");
        return;
    }
    logo(640, 300, 44 + 3 * float(std::sin(now_ * 4)), 1);
    centered(Font::Title, 640, 372, color::white, title, 900);
    const auto *episode = findEpisode(opened_.back().media, place_.episode);
    centered(Font::Body, 640, 412, color::dim,
             episode ? episodeName(episode->season, episode->number) + (episode->title.empty() ? "" : "  " + episode->title) : "Opening...", 900);
    hints({{"B", "Cancel"}});
}

void App::drawPlayback() {
    const auto &status = player_.status();
    if (status.buffering) {
        circle(640, 350, 54, fade(color::background, 0.6f));
        spinner(640, 350, 38, now_);
        centered(Font::Small, 640, 340, color::white, std::to_string(status.bufferPercent) + "%");
    }
    const bool visible = options_ || status.paused || status.buffering || seekTarget_ >= 0 || now_ <= overlayUntil_;
    const float alpha = visible ? 1 : 1 - std::clamp(float(now_ - overlayUntil_) / 0.3f, 0.0f, 1.0f);
    if (alpha > 0) {
        const ImU32 shade = fade(IM_COL32(0, 0, 0, 255), 0.85f * alpha), clear = IM_COL32(0, 0, 0, 0);
        gradientY(0, 0, width, 150, shade, clear);
        gradientY(0, 500, width, 220, clear, shade);
        text(Font::Title, margin, 34, fade(color::white, alpha), session_.source().title, 900);
        // Codec and decoder are shown so a software fallback is easy to spot.
        const auto codec = status.codec + " " + std::to_string(status.height) + "p, " +
                           (status.decoder.empty() || status.decoder == "no" ? "software" : status.decoder);
        text(Font::Small, width - margin - textWidth(Font::Small, codec), 40, fade(color::dim, alpha), codec);

        if (!episodesOpen_) {
            const double position = seekTarget_ >= 0 ? seekTarget_ : status.position;
            const float room = width - 2 * margin;
            auto part = [&](double seconds) {
                return status.duration > 0 ? room * float(std::clamp(seconds / status.duration, 0.0, 1.0)) : 0;
            };
            rect(margin, 634, room, 6, fade(color::white, 0.22f * alpha), 3);
            if (part(status.bufferedUntil) > 6) rect(margin, 634, part(status.bufferedUntil), 6, fade(color::white, 0.3f * alpha), 3);
            if (part(position) > 6) rect(margin, 634, part(position), 6, fade(color::coral, alpha), 3);
            circle(margin + part(position), 637, seekTarget_ >= 0 ? 11 : 8, fade(color::white, alpha));
            if (seekTarget_ >= 0) {
                const float x = std::clamp(margin + part(position), margin + 40.0f, width - margin - 40.0f);
                rect(x - 46, 580, 92, 36, fade(color::white, alpha), 8);
                centered(Font::Title, x, middle(Font::Title, 598), fade(color::background, alpha), formatTime(position));
            }
            text(Font::Body, margin, 654, fade(color::white, alpha), formatTime(position));
            const auto left = "-" + formatTime(std::max(status.duration - position, 0.0));
            text(Font::Body, width - margin - textWidth(Font::Body, left), 654, fade(color::white, alpha), left);
        }
        if (!options_ && !episodesOpen_) {
            Hints all{{"A", status.paused ? "Play" : "Pause"}, {"\xE2\x86\x90 \xE2\x86\x92", "10 s"}, {"L R", "60 s"}, {"X", "Options"}, {"B", "Stop"}};
            if (hasEpisodes()) all.insert(all.end() - 2, {"\xE2\x86\x93", "Episodes"});
            hints(all, alpha);
        }
    }
    if (const auto *next = options_ || episodesOpen_ ? nullptr : nextInCredits()) {
        const auto label = "Next episode  " + episodeName(next->season, next->number);
        const float w = textWidth(Font::Title, label) + 74, x = width - margin - w;
        rect(x, 500, w, 52, fade(color::background, 0.88f), 10);
        outline(x, 500, w, 52, fade(color::white, 0.35f), 1.5f, 10);
        text(Font::Title, x + 16 + key(x + 16, 526, "Y") + 12, middle(Font::Title, 526), color::white, label);
    }
    if (status.paused && !status.buffering && !options_ && !episodesOpen_) {
        circle(640, 350, 46, fade(color::background, 0.6f));
        rect(623, 330, 12, 40, color::white, 3);
        rect(645, 330, 12, 40, color::white, 3);
    }
    if (options_) drawOptions();
    else if (episodesOpen_) drawEpisodePanel();
}

void App::drawEpisodePanel() {
    auto &details = opened_.back();
    const auto seasons = seasonsOf(details.media);
    gradientY(0, 200, width, 180, fade(color::background, 0), fade(color::background, 0.94f));
    rect(0, 380, width, height - 380, fade(color::background, 0.94f));
    const int season = seasons[size_t(details.season)];
    text(Font::Title, margin, 372, color::white, seasons.size() > 1 ? "Season " + std::to_string(season) : "Episodes");
    float y = 416;
    drawEpisodes(details, episodesOf(details.media, season), y, true);
    Hints all{{"A", "Play"}, {"B", "Close"}};
    if (seasons.size() > 1) all.insert(all.begin() + 1, {"L R", "Season"});
    hints(all);
}

// Between two episodes.
void App::drawUpNext() {
    background();
    const auto &media = opened_.back().media;
    const auto *episode = findEpisode(media, upNext_->episode);
    if (!episode) return;
    drawBackdrop(&media.summary, 240, 0, 1040, 585, 585, 0.6f);
    constexpr float w = 480, h = 270, right = width - margin - w, top = 200;
    const auto picture = images_ ? images_->get(ImageKind::Still, episode->still) : ImageCache::Picture{nullptr, 0, true};
    rect(right, top, w, h, color::panel, 14);
    if (picture.texture) image(picture.texture, right, top, w, h, appearing(now_, picture.since, 0.3f), 14);
    else if (picture.failed) playSign(right + w / 2, top + h / 2, 44, fade(color::white, 0.35f));

    constexpr float room = right - margin - 48;
    float y = top - 6;
    text(Font::Title, margin, y, color::dim, upNext_->ask ? "Are you still watching?" : "Up next");
    y += 40;
    y += paragraph(Font::Huge, margin, y, room, 2, color::white, media.summary.title) + 8;
    auto name = episodeName(episode->season, episode->number);
    if (!episode->title.empty()) name += "  \xC2\xB7  " + episode->title;
    y += paragraph(Font::Title, margin, y, room, 1, color::text, name) + 10;
    y += paragraph(Font::Body, margin, y, room, 3, color::dim, episode->overview) + 26;
    y = std::max(y, top + h - 52);

    const int left = std::max(1, int(std::ceil(countdown - (now_ - upNext_->since))));
    const auto label = upNext_->ask ? std::string("Keep watching") : "Play in " + std::to_string(left);
    const float bw = upNext_->ask ? 250 : 200;
    rect(margin, y, bw, 52, color::white, 8);
    if (!upNext_->ask) { // fills up as the time runs out
        const float part = std::clamp(float((now_ - upNext_->since) / countdown), 0.0f, 1.0f);
        clip(margin, y, bw * part, 52);
        rect(margin, y, bw, 52, IM_COL32(176, 180, 196, 255), 8);
        unclip();
    }
    playSign(margin + 30, y + 26, 18, color::background);
    text(Font::Title, margin + 54, middle(Font::Title, y + 26), color::background, label);
    hints({{"A", upNext_->ask ? "Keep watching" : "Play now"}, {"B", "Stop"}});
}

void App::drawOptions() {
    constexpr float left = 860, line = 40;
    rect(left, 0, width - left, height, fade(color::background, 0.94f));
    const auto lines = options();
    int choice = 0;
    float y = 36, focusY = 0;
    for (const auto &option : lines) {
        if (option.choose && choice++ == optionFocus_) focusY = y;
        y += option.choose || option.disabled ? line : line + 14;
    }
    slide(optionScroll_, std::clamp(focusY - 420, 0.0f, std::max(y - 660, 0.0f)));
    choice = 0;
    y = 36 - optionScroll_;
    clip(left, 0, width - left, 664);
    for (const auto &option : lines) {
        if (option.disabled) {
            text(Font::Body, left + 58, middle(Font::Body, y + (line - 4) / 2), fade(color::dim, 0.45f), option.label);
            y += line;
            continue;
        }
        if (!option.choose) {
            text(Font::Title, left + 32, y + 12, color::white, option.label);
            y += line + 14;
            continue;
        }
        const bool focused = choice++ == optionFocus_;
        if (focused) rect(left + 20, y, width - left - 40, line - 4, color::white, 8);
        if (option.selected) circle(left + 40, y + (line - 4) / 2, 5, color::coral);
        text(Font::Body, left + 58, middle(Font::Body, y + (line - 4) / 2), focused ? color::background : option.selected ? color::white : color::dim,
             option.label, width - left - 100);
        y += line;
    }
    unclip();
    hints({{"A", "Choose"}, {"L R", "Section"}, {"B", "Close"}});
}

} // namespace pp
