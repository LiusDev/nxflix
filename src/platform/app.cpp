#include "app.hpp"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <map>
#include <set>
#include <utility>

#include "../core/catalog.hpp"
#include "crash_report.hpp"
#include "ui_draw.hpp"

namespace pp {
namespace {

using State = PlaybackSession::State;
constexpr int gridColumns = 7, genreColumns = 4;
constexpr size_t genreShelves = 8; // on Home
constexpr double resumeEarlier = 5, savePlaceEvery = 60; // seconds
constexpr double preloadAfter = 0.3, preloadedFor = 90; // seconds
constexpr double longestReplay = 30; // seconds
constexpr int mostUnattended = 3;  // episodes in a row before asking
constexpr size_t refreshed = 8;    // of each of the user's rows, at every start
constexpr size_t maxOpened = 20; // related titles on top of each other

std::string trackLabel(const std::string &language, const std::string &title, int id) {
    if (!title.empty() && !language.empty()) return title + " (" + language + ")";
    if (!title.empty() || !language.empty()) return title + language;
    return "Track " + std::to_string(id);
}

constexpr std::pair<int, const char *> subtitleSizes[] = {
    {75, "Small"}, {100, "Normal"}, {125, "Large"}, {150, "Very large"}};
constexpr std::pair<int, const char *> boosts[] = {{0, "Off"}, {8, "Medium"}, {14, "High"}}; // dB

// Moves the focus along a row; it stops at the ends.
void move(int &focus, unsigned pressed, size_t count) {
    if (pressed & ButtonLeft) --focus;
    if (pressed & ButtonRight) ++focus;
    focus = std::clamp(focus, 0, std::max(int(count) - 1, 0));
}

// Moves the focus in a grid. Returns false when it leaves at the top.
bool moveInGrid(int &focus, unsigned pressed, size_t count, int columns) {
    const int last = std::max(int(count) - 1, 0), column = focus % columns;
    if ((pressed & ButtonLeft) && column > 0) --focus;
    if ((pressed & ButtonRight) && column < columns - 1) ++focus;
    if ((pressed & ButtonDown) && focus / columns < last / columns) focus += columns;
    if (pressed & ButtonUp) {
        if (focus < columns) return false;
        focus -= columns;
    }
    focus = std::clamp(focus, 0, last);
    return true;
}

} // namespace

App::App(IMediaProvider &provider, MpvPlayer &player, Hooks hooks, Settings settings, ImageCache *images,
         History history, MyList list)
    : provider_(provider), player_(player), hooks_(std::move(hooks)), images_(images), settings_(settings),
      history_(std::move(history)), list_(std::move(list)), session_(player) {
    player_.setSubtitlePercent(settings_.subtitlePercent);
    movies_.title = "Movies";
    movies_.query.type = MediaType::Movie;
    series_.title = "Series";
    series_.query.type = MediaType::Series;
    for (auto &id : history_.undescribed()) refresh_.push_back(std::move(id));
    const auto going = history_.going();
    for (size_t i = 0; i < going.size() && i < refreshed; ++i) refresh_.push_back(going[i].title.id);
    for (size_t i = 0; i < list_.titles().size() && i < refreshed; ++i) refresh_.push_back(list_.titles()[i].id);
    loadHome();
    if (hooks_.checkUpdate && settings_.autoUpdate) updateJob_.start(hooks_.checkUpdate);
}

App::~App() {
    if (wasPlaying_) savePlace();
    if (settingsOpen_ && hooks_.saveSettings) hooks_.saveSettings(settings_);
}

void App::loadHome() {
    homeError_.clear();
    genresJob_.cancel();
    genreShelfJob_.cancel();
    homeJob_.start([this](const CancelFlag &cancel) { return provider_.getHome(cancel); });
}

void App::loadGenreShelf() {
    if (shelfGenres_.empty() || genreShelfJob_.running() || homeJob_.running() ||
        homeRow_ + 3 < int(home_.sections.size())) return;
    genreShelfJob_.start([this, name = shelfGenres_.back()](const CancelFlag &cancel) {
        return provider_.genreTitles(name, cancel);
    });
}

void App::updateOwnRows() {
    using Own = HomeSection::Own;
    ownRowsStale_ = false;
    going_ = history_.going();
    auto &sections = home_.sections;
    if (sections.empty()) return;
    // What was in focus stays in focus, wherever it goes.
    const auto focused = sections[size_t(homeRow_)].own;
    Shelf shelves[3];
    std::string titles[3];
    int before = 0;
    for (; before < int(sections.size()) && sections[size_t(before)].own != Own::No; ++before) {
        const auto &section = sections[size_t(before)];
        const auto &shelf = shelves[int(section.own)] = homeShelves_[size_t(before)];
        titles[int(section.own)] = section.items[size_t(shelf.focus)].id;
    }
    sections.erase(sections.begin(), sections.begin() + before);
    homeShelves_.erase(homeShelves_.begin(), homeShelves_.begin() + before);
    int row = -1, count = 0;
    auto add = [&](Own own, const char *name, std::vector<MediaSummary> items) {
        if (items.empty()) return;
        auto shelf = shelves[int(own)];
        const auto same = std::find_if(items.begin(), items.end(), [&](const MediaSummary &t) { return t.id == titles[int(own)]; });
        shelf.focus = same != items.end() ? int(same - items.begin()) : std::min(shelf.focus, int(items.size()) - 1);
        if (own == focused) row = count;
        sections.insert(sections.begin() + count, {name, std::move(items), false, own});
        homeShelves_.insert(homeShelves_.begin() + count, shelf);
        ++count;
    };
    std::vector<MediaSummary> going;
    for (const auto &g : going_) going.push_back(g.title);
    add(Own::Continue, "Continue watching", std::move(going));
    add(Own::List, "My list", list_.titles());
    const int old = homeRow_;
    // At the top, though, the first of these rows should not appear out of sight.
    if (homeRow_ == 0 && before == 0) return;
    homeRow_ = focused == Own::No ? homeRow_ - before + count : row >= 0 ? row : homeRow_;
    homeRow_ = std::clamp(homeRow_, 0, std::max(int(sections.size()) - 1, 0));
    homeScroll_ += float(homeRow_ - old) * ui::shelfHeight; // no movement to be seen
}

const History::Going *App::goingInFocus() const {
    if (splash_ || !opened_.empty() || tab_ != Tab::Home || resultsOpen_ || settingsOpen_ || barFocused_ ||
        ownRowsStale_ || home_.sections.empty() || home_.sections[size_t(homeRow_)].own != HomeSection::Own::Continue) return nullptr;
    return &going_[size_t(homeShelves_[size_t(homeRow_)].focus)];
}

// Starts the stream and loads the title's page at the same time.
void App::resume(const History::Going &going, bool fromStart) {
    const auto episode = going.episode; // `going` may be in a row that changes
    openTitle(MediaSummary(going.title));
    play(episode, fromStart);
}

void App::toggleList(const MediaSummary &title) {
    list_.toggle(title);
    ownRowsStale_ = true;
    if (hooks_.saveList) hooks_.saveList(list_);
}

// The user's own rows come from the SD card, so they are there at once. The
// server may have changed a title since; ask it quietly, one title at a time.
void App::refreshSaved() {
    if (refresh_.empty() || refreshJob_.running() || splash_ || now_ - splashEnded_ < 2) return;
    refreshJob_.start([this, id = refresh_.front()](const CancelFlag &cancel) { return provider_.getTitle(id, cancel); });
    refresh_.pop_front();
}

void App::loadGrid(Grid &grid, bool restart) {
    if (restart) {
        grid.items.clear();
        grid.loaded = grid.more = false;
        grid.focus = 0;
        grid.scroll = 0;
        grid.query.page = 1;
    }
    grid.error.clear();
    grid.job.start([this, query = grid.query](const CancelFlag &cancel) { return provider_.browse(query, cancel); });
}

void App::pollGrid(Grid &grid) {
    auto r = grid.job.poll();
    if (!r) return;
    if (!r->value) {
        grid.error = r->error;
        return;
    }
    std::set<std::string> known;
    for (const auto &item : grid.items) known.insert(item.id);
    const size_t before = grid.items.size();
    for (auto &item : r->value->items)
        if (known.insert(item.id).second) grid.items.push_back(std::move(item));
    grid.loaded = true;
    // A server that ignores "page" would send the first one for ever.
    grid.more = r->value->more && grid.items.size() > before;
    ++grid.query.page;
}

App::Grid *App::grid() {
    if (resultsOpen_) return &results_;
    if (tab_ == Tab::Movies) return &movies_;
    if (tab_ == Tab::Series) return &series_;
    if (tab_ == Tab::Genres && genreOpen_) return &genre_;
    return nullptr;
}

void App::showTab(Tab tab) {
    resultsOpen_ = genreOpen_ = false;
    results_.job.cancel();
    genre_.job.cancel();
    tab_ = tab;
    auto *shown = grid();
    if (shown && !shown->loaded && !shown->job.running()) loadGrid(*shown, true);
    if (tab == Tab::Home && home_.sections.empty() && !homeJob_.running()) loadHome();
}

bool App::search() {
    const auto query = hooks_.askSearchText();
    if (query.empty()) return false;
    showResults(query);
    return true;
}

void App::showResults(const std::string &query) {
    results_.title = "Results for \"" + query + "\"";
    results_.query = {};
    results_.query.text = query;
    resultsOpen_ = true;
    barFocused_ = false;
    loadGrid(results_, true);
}

void App::openTitle(const MediaSummary &title) {
    Details details;
    details.media.summary = title; // shown at once; the rest follows
    details.lastEpisode = history_.episodeOf(title.id);
    if (opened_.size() >= maxOpened) opened_.pop_front();
    opened_.push_back(std::move(details));
    loadDetails();
}

void App::loadDetails() {
    opened_.back().error.clear();
    detailsJob_.start([this, id = opened_.back().media.summary.id](const CancelFlag &cancel) {
        return provider_.getTitle(id, cancel);
    });
}

std::vector<App::DetailRow> App::detailRows(const Details &details) {
    std::vector<DetailRow> rows;
    if (!details.loaded) return rows;
    const bool series = details.media.summary.type == MediaType::Series;
    rows.push_back(DetailRow::Play);
    if (series && seasonsOf(details.media).size() > 1) rows.push_back(DetailRow::Seasons);
    if (series && !details.media.episodes.empty()) rows.push_back(DetailRow::Episodes);
    if (!details.media.related.empty()) rows.push_back(DetailRow::Related);
    return rows;
}

// What the Play button starts: the episode last played, or the first one.
std::string App::episodeToPlay(const Details &details) const {
    if (details.media.episodes.empty()) return {};
    if (findEpisode(details.media, details.lastEpisode)) return details.lastEpisode;
    return details.media.episodes.front().id;
}

// Puts the focus of the episode list on one.
void App::pointAt(Details &details, const std::string &id) {
    const auto *episode = findEpisode(details.media, id);
    if (!episode) return;
    const auto seasons = seasonsOf(details.media);
    details.season = int(std::find(seasons.begin(), seasons.end(), episode->season) - seasons.begin());
    details.episodes.focus = int(episode - episodesOf(details.media, episode->season).first);
}

const History::Place *App::placeOf(const std::string &episodeId) const {
    return history_.find(opened_.back().media.summary.id, episodeId);
}

// Follows the position while a title plays, and keeps it when it no longer does,
// whatever the reason. It is also saved on pause and once a minute, in case the
// console loses power.
void App::trackPlace() {
    if (session_.state() != State::Playing) {
        if (std::exchange(wasPlaying_, false)) savePlace();
        return;
    }
    const auto &status = player_.status();
    if (!wasPlaying_) {
        wasPlaying_ = true;
        placeSaved_ = now_;
    }
    if (status.duration > 0 && status.position > 0) {
        place_.position = seekTarget_ >= 0 ? seekTarget_ : status.position;
        place_.duration = status.duration;
    }
    const bool paused = std::exchange(wasPaused_, status.paused);
    if ((status.paused && !paused) || (!status.paused && now_ - placeSaved_ > savePlaceEvery)) savePlace();
}

void App::savePlace() {
    placeSaved_ = now_;
    if (place_.duration <= 0 || opened_.empty()) return;
    auto &details = opened_.back();
    const auto *after = episodeAfter(details.media, place_.episode);
    // Without the list of episodes, a finished one stays the one to go on with.
    history_.watched(details.media.summary.id, place_, after ? after->id : details.loaded ? "" : place_.episode);
    if (details.loaded) history_.describe(details.media);
    ownRowsStale_ = true;
    if (session_.state() != State::Playing) {
        const auto episode = history_.episodeOf(details.media.summary.id);
        if (!episode.empty()) details.lastEpisode = episode;
        pointAt(details, details.lastEpisode);
    }
    if (hooks_.saveHistory) hooks_.saveHistory(history_);
}

static bool sameTrack(const AudioTrackInfo &a, const AudioTrackInfo &b) {
    return a.language == b.language && a.title == b.title;
}

// The one audio track in a stream that has too many to hold them all.
static AudioTrackInfo heldAudio(const PlaybackSource &source) {
    for (const auto &a : source.audio)
        if (a.selected) return a;
    return {};
}

void App::play(const std::string &episodeId, bool fromStart) {
    crashStage("ui play");
    options_ = episodesOpen_ = false;
    upNext_.reset();
    replayUntil_ = -1;
    softwareHevcSince_ = -1;
    opened_.back().lastEpisode = episodeId;
    const auto *place = fromStart ? nullptr : placeOf(episodeId);
    resumeAt_ = place ? std::max(place->position - resumeEarlier, 0.0) : 0;
    place_ = {episodeId, 0, 0};
    wasPlaying_ = wasPaused_ = controlsHidden_ = false;
    seekTarget_ = heightChanged_ = -1;
    seekPending_ = switching_ = refused_ = reopened_ = false;
    playHeight_ = wantedHeight();
    const auto &title = opened_.back().media.summary.id;
    if (picked_.title != title) picked_ = {title, {}, {}};
    audioChoice_ = {};
    ticket_ = session_.begin();
    auto ahead = std::exchange(preload_, {});
    if (ahead.started && !ahead.failed && ahead.title == title && ahead.episode == episodeId && ahead.height == playHeight_) {
        const bool fresh = now_ - ahead.since < preloadedFor;
        if (ahead.refused && fresh) return session_.resolveFailed(ticket_, RefusedError().what());
        if (!ahead.source && !ahead.refused) return; // still being resolved; pollJobs() goes on
        if (ahead.source && fresh) return startSource(std::move(*ahead.source));
    }
    playJob_.start([this, id = title, episodeId, height = playHeight_,
                    audio = picked_.audio.value_or(AudioTrackInfo{})](const CancelFlag &cancel) {
        return provider_.getPlayback(id, episodeId, height, cancel, audio);
    });
}

void App::startSource(PlaybackSource source) {
    crashStage("playback resolved");
    std::fprintf(stderr, "playback: resolved %s\n", source.url.c_str());
    source.resume.position = resumeAt_;
    source.resume.audioLike = picked_.audio;
    source.resume.subtitleLike = picked_.subtitle;
    audioChoice_ = heldAudio(source);
    load(source);
}

void App::load(const PlaybackSource &source) {
    if (hooks_.refused) hooks_.refused(); // said of the stream before
    session_.resolved(ticket_, source);
}

// The server has refused the stream that plays or opens. Each source gets one
// chance; after the last one, pollJobs() shows the refusal.
void App::nextSource() {
    const int next = session_.source().number + 1;
    if (session_.state() == State::Playing) resumeAt_ = seekTarget_ >= 0 ? seekTarget_ : player_.status().position;
    options_ = episodesOpen_ = false;
    replayUntil_ = softwareHevcSince_ = seekTarget_ = -1;
    seekPending_ = switching_ = false;
    refused_ = true;
    resolveAgain(next);
}

void App::resolveAgain(int firstSource) {
    ticket_ = session_.begin(); // what the player still reports is about the old stream
    playJob_.start([this, id = opened_.back().media.summary.id, episode = place_.episode, height = playHeight_,
                    audio = audioChoice_, firstSource](const CancelFlag &cancel) {
        return provider_.getPlayback(id, episode, height, cancel, audio, firstSource);
    });
}

// Asking the server for a stream takes several round trips, most of the wait
// after pressing Play. So it is asked once the focus rests on something to play.
void App::preload() {
    std::string title, episode;
    if (upNext_) {
        title = opened_.back().media.summary.id;
        episode = upNext_->episode;
    } else if (const auto *going = goingInFocus()) {
        title = going->title.id;
        episode = going->episode;
    } else if (!opened_.empty() && opened_.back().loaded) {
        const auto &details = opened_.back();
        const auto rows = detailRows(details);
        const auto row = rows.empty() ? DetailRow::Related : rows[size_t(std::clamp(details.row, 0, int(rows.size()) - 1))];
        if (row == DetailRow::Play && canPlay(details)) {
            title = details.media.summary.id;
            episode = episodeToPlay(details);
        } else if (row == DetailRow::Episodes) {
            title = details.media.summary.id;
            const auto seasons = seasonsOf(details.media);
            const auto episodes = episodesOf(details.media, seasons[size_t(details.season)]);
            episode = episodes[size_t(details.episodes.focus)].id;
        }
    }
    const int height = wantedHeight();
    if (title != preload_.title || episode != preload_.episode || height != preload_.height) {
        playJob_.cancel();
        preload_ = {};
        preload_.title = title;
        preload_.episode = episode;
        preload_.height = height;
        preload_.since = now_;
    }
    if (title.empty() || preload_.started || now_ - preload_.since < preloadAfter) return;
    preload_.started = true;
    switching_ = false;
    const auto audio = picked_.title == title && picked_.audio ? *picked_.audio : AudioTrackInfo{};
    playJob_.start([this, title, episode, height, audio](const CancelFlag &cancel) {
        return provider_.getPlayback(title, episode, height, cancel, audio);
    });
}

// The lists behind the next tabs, so that they are there when opened.
void App::prefetchLists() {
    if (!provider_.hasCatalog() || splash_ || homeSince_ < 0 || !homeError_.empty() || now_ - splashEnded_ < 1) return;
    for (auto *list : {&movies_, &series_}) {
        if (list->job.running()) return; // one at a time
        if (list->loaded || !list->error.empty()) continue;
        return loadGrid(*list, true);
    }
}

int App::wantedHeight() const { return std::min(hooks_.maxHeight(), std::max(settings_.dockedHeight, 720)); }

// After docking, undocking or another choice of quality, looks for the variant that suits the new screen
// while the current one plays on. pollJobs() then changes over.
void App::followScreenHeight() {
    const int height = wantedHeight();
    if (height == playHeight_) {
        heightChanged_ = -1;
        return;
    }
    if (heightChanged_ < 0) heightChanged_ = ImGui::GetTime();
    if (ImGui::GetTime() - heightChanged_ < 1 || seekPending_) return;
    heightChanged_ = -1;
    playHeight_ = height;
    switchStream();
}

void App::switchStream() {
    switching_ = true;
    playJob_.start([this, id = opened_.back().media.summary.id, episode = opened_.back().lastEpisode, height = playHeight_,
                    audio = audioChoice_, source = session_.source().number](const CancelFlag &cancel) {
        return provider_.getPlayback(id, episode, height, cancel, audio, source);
    });
}

void App::chooseAudio(const AudioTrackInfo &audio) {
    picked_.audio = audio;
    if (sameTrack(audio, audioChoice_.id ? audioChoice_ : heldAudio(session_.source()))) return;
    audioChoice_ = audio;
    switchStream();
}

void App::pollUpdate() {
    if (auto r = updateJob_.poll()) {
        if (r->value) release_ = std::move(*r->value);
        else std::fprintf(stderr, "update: check failed: %s\n", r->error.c_str());
        if (release_) std::fprintf(stderr, "update: %s is out\n", release_->version.c_str());
        updateNote_ = !r->value ? "Could not check: " + r->error : release_ ? "" : "This is the latest version.";
    }
    if (auto r = downloadJob_.poll()) {
        if (r->value) {
            updateReady_ = exit_ = true;
        } else {
            updateError_ = r->error;
            std::fprintf(stderr, "update: %s\n", r->error.c_str());
        }
    }
}

// What is new after an update, or the download of the next one. Never during a film.
void App::updateDialog(unsigned pressed, unsigned held) {
    if (hooks_.news) {
        const float step = 600 * ImGui::GetIO().DeltaTime;
        if (held & ButtonDown) newsScroll_ += step;
        if (held & ButtonUp) newsScroll_ -= step;
        newsScroll_ = std::clamp(newsScroll_, 0.0f, newsRoom_);
        if (pressed & (ButtonA | ButtonB)) {
            hooks_.news.reset();
            if (hooks_.newsSeen) hooks_.newsSeen();
        }
        return;
    }
    if (updateReady_) return;
    if (pressed & ButtonB) { // until the next start
        downloadJob_.cancel();
        release_.reset();
        return;
    }
    if (pressed & ButtonA) updateError_.clear();
    if (updateError_.empty() && !downloadJob_.running())
        downloadJob_.start([this, release = *release_](const CancelFlag &cancel) {
            hooks_.downloadUpdate(release, updatePercent_, cancel);
            return true;
        });
}

void App::pollJobs() {
    pollUpdate();
    if (auto r = homeJob_.poll()) {
        if (r->value) {
            home_ = std::move(*r->value);
            homeShelves_.assign(home_.sections.size(), {});
            homeRow_ = 0;
            updateOwnRows();
            homeScroll_ = 0;
            genres_.clear();
            shelfGenres_.clear();
            for (const auto &name : home_.genres) genres_.push_back({name, 0, ""});
            genreFocus_ = std::clamp(genreFocus_, 0, std::max(int(genres_.size()) - 1, 0));
            if (provider_.hasCatalog())
                genresJob_.start([this](const CancelFlag &cancel) { return provider_.getGenres(cancel); });
        } else {
            homeError_ = r->error;
        }
        homeSince_ = now_;
    }
    if (auto r = genresJob_.poll()) {
        if (!r->value) {
            std::fprintf(stderr, "genres: %s\n", r->error.c_str()); // an older server; the names will do
        } else if (!r->value->empty()) {
            genres_ = std::move(*r->value);
            genreFocus_ = std::clamp(genreFocus_, 0, int(genres_.size()) - 1);
            auto largest = genres_;
            std::stable_sort(largest.begin(), largest.end(), [](const Genre &a, const Genre &b) { return a.count > b.count; });
            if (largest.size() > genreShelves) largest.resize(genreShelves);
            for (auto it = largest.rbegin(); it != largest.rend(); ++it) shelfGenres_.push_back(it->name);
        }
    }
    if (auto r = genreShelfJob_.poll()) {
        if (!r->value) {
            std::fprintf(stderr, "genre %s: %s\n", shelfGenres_.back().c_str(), r->error.c_str());
            shelfGenres_.clear(); // X tries again
        } else {
            if (!r->value->empty()) {
                home_.sections.push_back({shelfGenres_.back(), std::move(*r->value), false});
                homeShelves_.emplace_back();
            }
            shelfGenres_.pop_back();
        }
    }
    for (auto *g : {&movies_, &series_, &genre_, &results_}) pollGrid(*g);
    if (auto r = detailsJob_.poll(); r && !opened_.empty()) {
        auto &details = opened_.back();
        if (r->value) {
            // Lists may know more about a title than its own page.
            auto known = std::move(details.media.summary);
            details.media = std::move(*r->value);
            auto &summary = details.media.summary;
            if (summary.poster.empty()) summary.poster = known.poster;
            if (summary.backdrop.empty()) summary.backdrop = known.backdrop;
            if (summary.nextAir.empty()) summary.nextAir = known.nextAir;
            details.loaded = true;
            pointAt(details, details.lastEpisode); // the episode to go on with
            // The user's rows show the same title.
            if (history_.describe(details.media)) savedChanged_ = true;
            if (list_.update(details.media.summary)) savedChanged_ = true;
        } else {
            details.error = r->error;
            details.failedAt = now_;
        }
    }
    if (auto r = refreshJob_.poll()) {
        if (!r->value) std::fprintf(stderr, "saved title: %s\n", r->error.c_str());
        else if (const bool described = history_.describe(*r->value); list_.update(r->value->summary) || described) savedChanged_ = true;
    }
    if (savedChanged_ && !refreshJob_.running() && refresh_.empty()) {
        savedChanged_ = false;
        ownRowsStale_ = true;
        if (hooks_.saveHistory) hooks_.saveHistory(history_);
        if (hooks_.saveList) hooks_.saveList(list_);
    }
    if (auto r = playJob_.poll()) {
        if (preload_.started) { // nobody has pressed Play yet
            preload_.since = now_;
            if (r->value) preload_.source = std::move(*r->value);
            else if (r->error == RefusedError().what()) preload_.refused = true;
            else preload_.failed = true; // Play asks again, and shows the error
        } else if (std::exchange(switching_, false)) {
            if (session_.state() != State::Playing) return;
            const auto held = heldAudio(session_.source());
            if (!r->value) {
                std::fprintf(stderr, "playback: keeping this stream: %s\n", r->error.c_str());
                audioChoice_ = held;
            } else if (r->value->height != session_.source().height || !sameTrack(heldAudio(*r->value), held)) {
                const auto &status = player_.status();
                auto &resume = r->value->resume;
                resume.position = resumeAt_ = seekTarget_ >= 0 ? seekTarget_ : status.position;
                resume.paused = status.paused;
                for (const auto &a : status.audio)
                    if (a.selected) resume.audio = a.id;
                resume.subtitle = 0;
                for (size_t i = 0; i < status.subtitles.size(); ++i)
                    if (status.subtitles[i].selected && replayUntil_ < 0) resume.subtitle = int(i) + 1;
                replayUntil_ = -1;
                std::fprintf(stderr, "playback: %dp to %dp at %.1f s\n", session_.source().height, r->value->height,
                             resume.position);
                seekTarget_ = -1;
                seekPending_ = false;
                ticket_ = session_.begin();
                load(*r->value);
            }
        } else if (r->value) {
            startSource(std::move(*r->value));
        } else {
            std::fprintf(stderr, "playback: resolve failed: %s\n", r->error.c_str());
            session_.resolveFailed(ticket_, refused_ ? RefusedError().what() : r->error);
        }
    }
}

void App::frame(unsigned pressed, unsigned held, const Touch &touch) {
    now_ = ImGui::GetTime();
    ui::begin();
    touch_.begin(touch, now_, ImGui::GetIO().DeltaTime);
    if (pressed) byTouch_ = false;
    if (touch_.down()) byTouch_ = true;
    update(pressed | std::exchange(tapped_, 0), held);
    if (const auto *under = touch_.pressed()) ui::rect(under->x, under->y, under->w, under->h, ui::fade(ui::color::white, 0.12f), 8);
    touch_.end();
}

void App::onTap(float x, float y, float w, float h, unsigned button, const std::function<void()> &focus, unsigned hold) {
    ui::cut(x, y, w, h);
    const auto action = [&](unsigned press) {
        return [this, press, focus] {
            if (focus) focus();
            tapped_ |= press;
        };
    };
    touch_.target(x, y, w, h, action(button), hold ? TouchInput::Action(action(hold)) : nullptr);
}

void App::onDrag(float x, float y, float w, float h, TouchInput::Axis axis, float &scroll, float most, std::function<void()> refocus) {
    ui::cut(x, y, w, h);
    touch_.area(x, y, w, h, axis, &scroll, [&scroll, most, refocus = std::move(refocus)](float by) {
        scroll = std::clamp(scroll - by, 0.0f, std::max(most, 0.0f));
        if (refocus) refocus();
    });
}

// Shows or hides the controls, as Up does. Twice at one side of the film: 10 seconds.
void App::tapFilm() {
    const int side = touch_.x() < 427 ? -1 : touch_.x() > 853 ? 1 : 0;
    const bool again = side && side == filmSide_ && now_ - filmTapped_ < 0.35;
    tapped_ |= !again ? ButtonUp : side < 0 ? ButtonLeft : ButtonRight;
    filmSide_ = side;
    filmTapped_ = now_;
}

// mpv seeks once the finger has let go; see updateSeek().
void App::scrub(double part) {
    const auto &status = player_.status();
    if (session_.state() != State::Playing || status.duration <= 0) return;
    seekTarget_ = std::clamp(part * status.duration, 0.0, std::max(status.duration - 5, 0.0));
    seekPending_ = true;
    seekChanged_ = ImGui::GetTime();
    overlayUntil_ = now_ + 4;
    controlsHidden_ = false;
    unattended_ = 0;
}

void App::update(unsigned pressed, unsigned held) {
    bool ended = false;
    const auto events = player_.poll();
    // Asked after the events, which may already hold the player's vaguer error.
    if ((session_.state() == State::Loading || session_.state() == State::Playing) && hooks_.refused && hooks_.refused()) nextSource();
    for (const auto &event : events) {
        const bool playing = session_.state() == State::Playing;
        // Once more with a new address: the fault may lie in the old one.
        if (event.type == PlayerEvent::Type::Failed && session_.state() == State::Loading && !std::exchange(reopened_, true)) {
            std::fprintf(stderr, "playback: did not open, asking again\n");
            resolveAgain(session_.source().number);
            continue;
        }
        session_.handle(event);
        ended = playing && event.type == PlayerEvent::Type::Ended && session_.state() == State::Idle;
    }
    trackPlace(); // before a job can replace the stream
    if (ended) playbackEnded();
    pollJobs();
    // On the TV, the TV makes it louder.
    if (const int boost = hooks_.maxHeight() >= 1080 ? 0 : settings_.boost; boost != boost_) player_.setBoost(boost_ = boost);
    if (pressed & ButtonPlus) exit_ = true;

    if (session_.state() != State::Idle) {
        updatePlayback(pressed, held);
        // The network and the GPU are the player's, but for a few small pictures.
        const bool pictures = episodesOpen_ && !player_.status().buffering;
        if (images_ && !pictures) images_->pause();
        trackPlace();
        if (session_.state() == State::Playing) drawPlayback();
        else if (session_.state() != State::Idle) drawOpening();
        if (images_ && pictures) images_->endFrame(now_);
        if (session_.state() != State::Idle) return;
        pressed = held = 0;
    }

    pressed = repeated(pressed, held);
    if (splash_ && splashDone()) {
        splash_ = false;
        splashEnded_ = now_;
    }
    if (upNext_) {
        updateUpNext(pressed);
        pressed = held = 0;
    }
    if (upNext_ || session_.state() != State::Idle) { // no dialog between two episodes
        upNext_ ? drawUpNext() : drawOpening();
        if (session_.state() == State::Idle) preload();
        if (images_) images_->endFrame(now_);
        return;
    }
    if (ownRowsStale_ && opened_.empty()) updateOwnRows();
    const bool dialog = !splash_ && dialogOpen();
    if (dialog) {
        updateDialog(pressed, held);
        pressed = held = 0; // nothing for the screen behind it
    } else if (menu_) {
        updateMenu(pressed);
        pressed = held = 0;
    }
    if (ownRowsStale_ && opened_.empty()) updateOwnRows();
    if (splash_) {
        drawSplash();
    } else if (!opened_.empty()) {
        updateDetails(pressed);
        if (session_.state() != State::Idle) drawOpening();
        else if (!opened_.empty()) drawDetails();
        else drawBrowsing();
    } else {
        updateBrowsing(pressed);
        if (session_.state() != State::Idle) drawOpening();
        else if (!opened_.empty()) drawDetails();
        else drawBrowsing();
    }
    if (session_.state() == State::Idle) {
        preload();
        prefetchLists();
        refreshSaved();
        if (menu_) drawMenu();
    }
    if (dialog && hooks_.news) drawNews();
    else if (dialog && release_) drawUpdate();
    if (images_) images_->endFrame(now_);
}

// A held direction repeats.
unsigned App::repeated(unsigned pressed, unsigned held) {
    constexpr unsigned directions = ButtonUp | ButtonDown | ButtonLeft | ButtonRight;
    if (pressed & directions) {
        navRepeat_ = now_ + 0.35;
    } else if ((held & directions) && now_ >= navRepeat_) {
        pressed |= held & directions;
        navRepeat_ = now_ + 0.09;
    }
    return pressed;
}

bool App::keepAwake() const {
    if (session_.state() == State::Playing) return !player_.status().paused;
    return session_.state() == State::Resolving || session_.state() == State::Loading || (upNext_ && !upNext_->ask);
}

// --- Between episodes ---

// The stream played to its end, and the place has been saved. A stream that broke
// off long before that is no reason to go on.
void App::playbackEnded() {
    if (!settings_.autoNext || opened_.empty() || !place_.finished()) return;
    if (const auto *next = episodeAfter(opened_.back().media, place_.episode))
        upNext_ = UpNext{next->id, now_, unattended_ >= mostUnattended};
}

void App::updateUpNext(unsigned pressed) {
    if (pressed & ButtonB) return upNext_.reset(); // to the title's page
    const bool chosen = pressed & ButtonA;
    if (!chosen && (upNext_->ask || now_ - upNext_->since < countdown)) return;
    unattended_ = chosen ? 0 : unattended_ + 1;
    play(std::string(upNext_->episode));
}

const Episode *App::nextInCredits() const {
    const auto &status = player_.status();
    const History::Place now{"", seekTarget_ >= 0 ? seekTarget_ : status.position, status.duration};
    return now.finished() ? episodeAfter(opened_.back().media, place_.episode) : nullptr;
}

bool App::hasEpisodes() const { return opened_.back().loaded && opened_.back().media.episodes.size() > 1; }

void App::playEpisode(const std::string &episode) {
    trackPlace();
    savePlace(); // of the one that plays now
    play(episode);
}

// The list of episodes on top of the film.
void App::updateEpisodes(unsigned pressed) {
    auto &details = opened_.back();
    if (pressed & (ButtonB | ButtonUp)) {
        episodesOpen_ = false;
        return;
    }
    const auto seasons = seasonsOf(details.media);
    const int season = details.season;
    if (pressed & ButtonL) --details.season;
    if (pressed & ButtonR) ++details.season;
    details.season = std::clamp(details.season, 0, int(seasons.size()) - 1);
    if (details.season != season) details.episodes = {};
    const auto episodes = episodesOf(details.media, seasons[size_t(details.season)]);
    move(details.episodes.focus, pressed, episodes.size());
    if (!(pressed & ButtonA)) return;
    const auto id = episodes[size_t(details.episodes.focus)].id;
    if (id == place_.episode) episodesOpen_ = false;
    else playEpisode(id);
}

// --- Subtitles for what was missed ---

// Someone who watches without subtitles and goes back a little wants to hear
// something again. The subtitles help until the film is where it was.
void App::replaySubtitles(double from) {
    if (replayUntil_ >= 0) {
        replayUntil_ = std::max(replayUntil_, from + 2);
        return;
    }
    const auto &status = player_.status();
    const auto &all = status.subtitles;
    if (!settings_.replaySubtitles || std::any_of(all.begin(), all.end(), [](const auto &s) { return s.selected; })) return;
    auto language = settings_.subtitleLanguage;
    if (language.empty()) // the one being spoken
        for (const auto &a : status.audio)
            if (a.selected) language = a.language;
    const auto found = std::find_if(all.begin(), all.end(), [&](const auto &s) { return sameLanguage(language, s.language); });
    if (found == all.end()) return;
    player_.selectSubtitle(int(found - all.begin()) + 1);
    replayUntil_ = from + 2;
}

void App::endReplay() {
    if (std::exchange(replayUntil_, -1) >= 0) player_.selectSubtitle(0);
}

// --- What to do with a title ---

void App::openMenu(const MediaSummary &title, const History::Going *going, std::function<void()> reload) {
    Menu menu{title, {}, 0};
    if (going) {
        menu.lines.push_back({going->position > 0 ? "Resume" : "Play", false, [this, g = *going] { resume(g, false); }});
        if (going->position > 0) menu.lines.push_back({"Start over", false, [this, g = *going] { resume(g, true); }});
    }
    menu.lines.push_back({title.type == MediaType::Series ? "Episodes and details" : "Details", false, [this, title] { openTitle(title); }});
    menu.lines.push_back({list_.has(title.id) ? "Remove from My list" : "Add to My list", false, [this, title] { toggleList(title); }});
    if (going)
        menu.lines.push_back({"Remove from Continue watching", false, [this, id = title.id] {
                                  history_.hide(id);
                                  ownRowsStale_ = true;
                                  if (hooks_.saveHistory) hooks_.saveHistory(history_);
                              }});
    if (reload) menu.lines.push_back({"Reload this page", false, std::move(reload)});
    menu_ = std::move(menu);
}

void App::updateMenu(unsigned pressed) {
    if (pressed & ButtonUp) --menu_->focus;
    if (pressed & ButtonDown) ++menu_->focus;
    menu_->focus = std::clamp(menu_->focus, 0, int(menu_->lines.size()) - 1);
    if (pressed & (ButtonB | ButtonX)) return menu_.reset();
    if (!(pressed & ButtonA)) return;
    const auto choose = std::move(menu_->lines[size_t(menu_->focus)].choose);
    menu_.reset();
    choose();
}

// "" = the stream's own choice. A code from config.json that is not in the list is kept.
static std::string nextLanguage(const std::string &now, int by) {
    auto codes = languageCodes();
    codes.insert(codes.begin(), "");
    auto at = std::find_if(codes.begin(), codes.end(), [&](const std::string &c) { return c == now || sameLanguage(now, c); });
    if (at == codes.end()) at = codes.insert(at, now);
    return codes[size_t(int(at - codes.begin()) + by + int(codes.size())) % codes.size()];
}

std::vector<App::Setting> App::settings() {
    const auto language = [](const std::string &code) { return code.empty() ? std::string("The film's own") : languageName(code); };
    const auto onOff = [](bool on) { return std::string(on ? "On" : "Off"); };
    std::vector<Setting> out;
    out.push_back({"Audio language", language(settings_.audioLanguage), "Used whenever a film has it.",
                   [this](int by) { settings_.audioLanguage = nextLanguage(settings_.audioLanguage, by); }});
    out.push_back({"Subtitles", onOff(settings_.subtitles), "Whether a film starts with subtitles. You can always turn them on or off while watching.",
                   [this](int) { settings_.subtitles = !settings_.subtitles; }});
    out.push_back({"Subtitle language", language(settings_.subtitleLanguage),
                   "Titles and descriptions are shown in it too, if the server has them.",
                   [this](int by) { settings_.subtitleLanguage = nextLanguage(settings_.subtitleLanguage, by); }});
    size_t size = 1;
    for (size_t i = 0; i < std::size(subtitleSizes); ++i)
        if (subtitleSizes[i].first == settings_.subtitlePercent) size = i;
    out.push_back({"Subtitle size", subtitleSizes[size].second, "",
                   [this, size](int by) { settings_.subtitlePercent = subtitleSizes[(size + size_t(by + 4)) % 4].first; }});
    size_t louder = 0;
    for (size_t i = 0; i < std::size(boosts); ++i)
        if (boosts[i].first == settings_.boost) louder = i;
    out.push_back({"Louder in the hand", boosts[louder].second,
                   "For the console's quiet speakers, and for headphones. Loud scenes are held back, so they do not crackle.",
                   [this, louder](int by) { settings_.boost = boosts[(louder + size_t(by + 3)) % 3].first; }});
    out.push_back({"Quality on the TV", settings_.dockedHeight >= 1080 ? "1080p" : "720p", "For the docked console. In the hand it is 720p.",
                   [this](int) { settings_.dockedHeight = settings_.dockedHeight >= 1080 ? 720 : 1080; }});
    out.push_back({"Play the next episode", onOff(settings_.autoNext), "By itself, a few seconds after an episode ends.",
                   [this](int) { settings_.autoNext = !settings_.autoNext; }});
    out.push_back({"Subtitles after going back", onOff(settings_.replaySubtitles),
                   "When they are off and you go back up to 30 seconds, they show until the film is where it was.",
                   [this](int) { settings_.replaySubtitles = !settings_.replaySubtitles; }});
    if (hooks_.checkUpdate) {
        out.push_back({"Automatic updates", onOff(settings_.autoUpdate), "Looks for a new version at every start, and installs it.",
                       [this](int) { settings_.autoUpdate = !settings_.autoUpdate; }});
        out.push_back({"Check for updates", updateJob_.running() ? "Checking" : "Version " + hooks_.version, updateNote_, nullptr, [this] {
                           if (updateJob_.running()) return;
                           updateNote_.clear();
                           updateJob_.start(hooks_.checkUpdate);
                       }});
    } else if (!hooks_.version.empty()) {
        out.push_back({"Version", hooks_.version, "This copy does not update itself.", nullptr});
    }
    return out;
}

void App::updateSettings(unsigned pressed) {
    const auto lines = settings();
    if (pressed & (ButtonB | ButtonMinus)) return closeSettings();
    if (pressed & ButtonUp) --settingFocus_;
    if (pressed & ButtonDown) ++settingFocus_;
    settingFocus_ = std::clamp(settingFocus_, 0, int(lines.size()) - 1);
    const auto &line = lines[size_t(settingFocus_)];
    if (line.change && (pressed & (ButtonLeft | ButtonRight | ButtonA))) line.change(pressed & ButtonLeft ? -1 : 1);
    else if (line.press && (pressed & ButtonA)) line.press();
}

void App::closeSettings() {
    settingsOpen_ = false;
    if (hooks_.saveSettings) hooks_.saveSettings(settings_);
    player_.setSubtitlePercent(settings_.subtitlePercent);
    const bool titles = settings_.subtitleLanguage != settingsBefore_.subtitleLanguage;
    if (!titles && settings_.audioLanguage == settingsBefore_.audioLanguage && settings_.subtitles == settingsBefore_.subtitles) return;
    player_.setLanguages(settings_.audioLanguage, settings_.subtitleLanguage, settings_.subtitles);
    provider_.setLanguages(settings_.audioLanguage, settings_.subtitleLanguage);
    picked_ = {};
    if (!titles) return;
    refresh_.clear();
    for (const auto &g : history_.going()) refresh_.push_back(g.title.id);
    for (const auto &t : list_.titles()) refresh_.push_back(t.id);
    loadHome(); // everything on screen is in the old language
    for (auto *list : {&movies_, &series_, &genre_, &results_})
        if (list->loaded || list->job.running()) loadGrid(*list, true);
}

void App::updateBrowsing(unsigned pressed) {
    if (settingsOpen_) return updateSettings(pressed);
    if (pressed & ButtonMinus) {
        settingsOpen_ = true;
        settingFocus_ = 0;
        updateNote_.clear();
        settingsBefore_ = settings_;
        return;
    }
    if (pressed & ButtonY) {
        search();
        return;
    }
    const int tabs = provider_.hasCatalog() ? 4 : 1;
    int tab = int(tab_);
    if ((pressed & ButtonL) || (barFocused_ && (pressed & ButtonLeft))) --tab;
    if ((pressed & ButtonR) || (barFocused_ && (pressed & ButtonRight))) ++tab;
    if (tab != int(tab_) && tab >= 0 && tab < tabs) return showTab(Tab(tab));

    auto *shown = grid();
    if (!shown && tab_ == Tab::Home) {
        loadGenreShelf();
        if (!homeError_.empty() && !homeJob_.running() && now_ - homeSince_ > 10) loadHome();
    }
    if (pressed & ButtonB) {
        if (resultsOpen_ || (tab_ == Tab::Genres && genreOpen_)) {
            shown->job.cancel();
            (resultsOpen_ ? resultsOpen_ : genreOpen_) = false;
            barFocused_ = false;
            // The tab below may have been left before it was loaded.
            if (auto *below = grid(); below && !below->loaded && !below->job.running()) loadGrid(*below, true);
        } else if (tab_ != Tab::Home) {
            barFocused_ = false;
            showTab(Tab::Home);
        } else {
            homeRow_ = 0;
        }
        return;
    }
    if (pressed & ButtonX) {
        const auto reload = [this] {
            if (auto *list = grid()) loadGrid(*list, true);
            else loadHome();
        };
        const MediaSummary *title = nullptr;
        if (shown && !shown->items.empty()) title = &shown->items[size_t(shown->focus)];
        if (!shown && tab_ == Tab::Home && !home_.sections.empty())
            title = &home_.sections[size_t(homeRow_)].items[size_t(homeShelves_[size_t(homeRow_)].focus)];
        return title && !barFocused_ ? openMenu(*title, goingInFocus(), reload) : reload();
    }
    if (barFocused_) {
        if (pressed & (ButtonDown | ButtonA)) barFocused_ = false;
        return;
    }

    if (shown) {
        if (!moveInGrid(shown->focus, pressed, shown->items.size(), gridColumns)) barFocused_ = tabs > 1;
        const int left = int(shown->items.size()) - shown->focus;
        if (shown->more && !shown->job.running() && shown->error.empty() && left <= 2 * gridColumns)
            loadGrid(*shown, false);
        if ((pressed & ButtonA) && !shown->items.empty()) openTitle(shown->items[size_t(shown->focus)]);
    } else if (tab_ == Tab::Genres) {
        if (!moveInGrid(genreFocus_, pressed, genres_.size(), genreColumns)) barFocused_ = true;
        if ((pressed & ButtonA) && !genres_.empty()) {
            genre_.title = genre_.query.genre = genres_[size_t(genreFocus_)].name;
            genreOpen_ = true;
            loadGrid(genre_, true);
        }
    } else if (!home_.sections.empty()) {
        if (pressed & ButtonUp) {
            if (homeRow_ == 0) barFocused_ = tabs > 1;
            else --homeRow_;
        }
        if ((pressed & ButtonDown) && homeRow_ + 1 < int(home_.sections.size())) ++homeRow_;
        const auto &items = home_.sections[size_t(homeRow_)].items;
        auto &shelf = homeShelves_[size_t(homeRow_)];
        move(shelf.focus, pressed, items.size());
        if (!(pressed & ButtonA) || items.empty()) return;
        if (const auto *going = goingInFocus()) resume(*going, false);
        else openTitle(items[size_t(shelf.focus)]);
    }
}

void App::updateDetails(unsigned pressed) {
    if (pressed & ButtonY) {
        if (!search()) return;
        detailsJob_.cancel();
        opened_.clear();
        return;
    }
    if (pressed & ButtonB) {
        detailsJob_.cancel();
        opened_.pop_back();
        return;
    }
    auto &details = opened_.back();
    if (!details.error.empty() && (pressed & ButtonX)) loadDetails();
    const auto rows = detailRows(details);
    if (rows.empty()) return;
    if (pressed & ButtonUp) --details.row;
    if (pressed & ButtonDown) ++details.row;
    details.row = std::clamp(details.row, 0, int(rows.size()) - 1);
    const auto row = rows[size_t(details.row)];

    const auto seasons = seasonsOf(details.media);
    const int season = details.season;
    if (row == DetailRow::Seasons) move(details.season, pressed, seasons.size());
    if (pressed & ButtonL) --details.season;
    if (pressed & ButtonR) ++details.season;
    details.season = std::clamp(details.season, 0, std::max(int(seasons.size()) - 1, 0));
    if (details.season != season) details.episodes = {};

    if (row == DetailRow::Play) {
        const auto episode = episodeToPlay(details);
        move(details.button, pressed, canPlay(details) ? 2 : 1);
        if ((pressed & ButtonA) && (details.button == 1 || !canPlay(details))) toggleList(details.media.summary);
        else if (pressed & ButtonA) play(episode);
        else if ((pressed & ButtonX) && placeOf(episode)) play(episode, true);
    } else if (row == DetailRow::Seasons) {
        if (pressed & ButtonA) ++details.row;
    } else if (row == DetailRow::Episodes) {
        const auto episodes = episodesOf(details.media, seasons[size_t(details.season)]);
        move(details.episodes.focus, pressed, episodes.size());
        const auto &episode = episodes[size_t(details.episodes.focus)].id;
        if (pressed & ButtonA) play(episode);
        else if ((pressed & ButtonX) && placeOf(episode)) play(episode, true);
    } else {
        move(details.related.focus, pressed, details.media.related.size());
        const auto &title = details.media.related[size_t(details.related.focus)];
        if (pressed & ButtonA) openTitle(MediaSummary(title));
        else if (pressed & ButtonX) openMenu(title, nullptr, nullptr);
    }
}

void App::rejectSoftwareHevc() {
    const auto &status = player_.status();
    if (status.codec != "hevc" || status.decoder != "no") {
        softwareHevcSince_ = -1;
    } else if (softwareHevcSince_ < 0) {
        softwareHevcSince_ = ImGui::GetTime();
    } else if (ImGui::GetTime() - softwareHevcSince_ > 1.5) {
        session_.fail("This HEVC file cannot use the hardware decoder, and software decoding is too slow. "
                      "Re-encode it as 8- or 10-bit 4:2:0 HEVC, or as H.264.");
    }
}

// Left and right move by 10 seconds, L and R by a minute; holding repeats, and
// speeds up. mpv seeks once, when the target has settled, because every seek
// drops what was being downloaded.
void App::updateSeek(unsigned pressed, unsigned held) {
    const auto &status = player_.status();
    const double now = ImGui::GetTime();
    auto stepOf = [](unsigned buttons) {
        return buttons & ButtonLeft ? -10 : buttons & ButtonRight ? 10 : buttons & ButtonL ? -60 : buttons & ButtonR ? 60 : 0;
    };
    int step = stepOf(pressed);
    if (step) {
        seekRepeat_ = now + 0.4;
        holdStarted_ = now;
    } else if (seekPending_ && now >= seekRepeat_ && (step = stepOf(held))) {
        seekRepeat_ = now + 0.12;
        if (now - holdStarted_ > 2.5) step *= 3;
    }
    if (step) {
        if (seekTarget_ < 0) seekTarget_ = status.position;
        seekTarget_ = std::max(seekTarget_ + step, 0.0);
        // Not to the very end, which would close the title
        if (status.duration > 0) seekTarget_ = std::min(seekTarget_, std::max(status.duration - 5, 0.0));
        seekPending_ = true;
        seekChanged_ = now;
        overlayUntil_ = now + 4;
    } else if (seekPending_ && !stepOf(held) && now - seekChanged_ > 0.25) {
        const double back = status.position - seekTarget_;
        if (back > 0 && back <= longestReplay) replaySubtitles(status.position);
        else endReplay();
        player_.seekTo(seekTarget_);
        seekPending_ = false;
        seekChanged_ = now;
    } else if (seekTarget_ >= 0 && !seekPending_ && !status.seeking && now - seekChanged_ > 0.5) {
        seekTarget_ = -1; // mpv is there
    }
    if (replayUntil_ >= 0 && seekTarget_ < 0 && status.position > replayUntil_) endReplay();
}

bool App::controlsWanted() const {
    const auto &status = player_.status();
    return status.paused || status.buffering || seekTarget_ >= 0 || now_ <= overlayUntil_;
}

void App::updatePlayback(unsigned pressed, unsigned held) {
    if (session_.state() != State::Playing) {
        seekTarget_ = -1;
        overlayUntil_ = now_ + 4;
        if (pressed & ButtonB) {
            playJob_.cancel();
            session_.cancel();
        }
        return;
    }
    followScreenHeight();
    // The page may have failed to load when the film was started from Home.
    auto &details = opened_.back();
    if (!details.loaded && !details.error.empty() && now_ - details.failedAt > 20) loadDetails();
    if (!controlsWanted()) controlsHidden_ = false;
    if (pressed) {
        const bool hide = (pressed & ButtonUp) && !(held & (ButtonLeft | ButtonRight)) && !options_ && !episodesOpen_ &&
                          controlsWanted() && !controlsHidden_;
        controlsHidden_ = hide;
        overlayUntil_ = hide ? 0 : now_ + 4;
        unattended_ = 0;
    }
    if (episodesOpen_) {
        updateEpisodes(repeated(pressed, held));
        if (session_.state() != State::Playing) return;
    } else if (pressed & ButtonX) {
        endReplay(); // the menu shows the user's own choice
        options_ = !options_;
        optionFocus_ = 0;
        optionName_.clear();
        optionScroll_ = 0;
    } else if (options_) {
        updateOptions(pressed, held);
    } else if (pressed & ButtonB) {
        playJob_.cancel();
        session_.cancel();
        return;
    } else if (pressed & ButtonA) {
        player_.togglePause();
    } else if (const auto *next = pressed & ButtonY ? nextInCredits() : nullptr) {
        return playEpisode(std::string(next->id));
    } else if ((pressed & ButtonDown) && !(held & (ButtonLeft | ButtonRight)) && hasEpisodes()) {
        episodesOpen_ = true;
        pointAt(details, place_.episode);
        return;
    }
    const bool menu = options_ || episodesOpen_;
    updateSeek(menu ? 0 : pressed, menu ? 0 : held);
    rejectSoftwareHevc();
}

std::vector<App::Option> App::options() {
    const auto &status = player_.status();
    std::vector<Option> out;
    out.push_back({"Audio", false, nullptr});
    for (const auto &a : status.audio)
        out.push_back({trackLabel(a.language, a.title, a.id), a.selected, [this, a] {
                           picked_.audio = a;
                           player_.selectAudio(a.id);
                       }});
    if (const auto &many = session_.source().audio; !many.empty()) {
        out.resize(1);
        const auto now = audioChoice_.id ? audioChoice_ : heldAudio(session_.source());
        for (const auto &a : many)
            out.push_back({trackLabel(a.language, a.title, a.id), sameTrack(a, now), [this, a] { chooseAudio(a); }});
    }
    out.push_back({"Subtitles", false, nullptr});
    const bool none = std::none_of(status.subtitles.begin(), status.subtitles.end(),
                                   [](const SubtitleTrackInfo &s) { return s.selected; });
    out.push_back({"Off", none, [this] {
                       picked_.subtitle = SubtitleTrackInfo{-1, "", "", "", false};
                       player_.selectSubtitle(0);
                   }});
    for (int number = 1; number <= int(status.subtitles.size()); ++number) {
        const auto &s = status.subtitles[size_t(number) - 1];
        out.push_back({trackLabel(s.language, s.title, number), s.selected, [this, number, s] {
                           picked_.subtitle = s;
                           player_.selectSubtitle(number);
                       }});
    }
    out.push_back({"Subtitle size", false, nullptr});
    for (const auto &[percent, name] : subtitleSizes)
        out.push_back({name, settings_.subtitlePercent == percent, [this, percent = percent] {
                           settings_.subtitlePercent = percent;
                           player_.setSubtitlePercent(percent);
                           if (hooks_.saveSettings) hooks_.saveSettings(settings_);
                       }});
    const bool docked = hooks_.maxHeight() >= 1080;
    if (!docked) {
        out.push_back({"Louder", false, nullptr});
        for (const auto &[boost, name] : boosts)
            out.push_back({name, settings_.boost == boost, [this, boost = boost] {
                               settings_.boost = boost;
                               if (hooks_.saveSettings) hooks_.saveSettings(settings_);
                           }});
    }
    // The console's own screen has 720 lines, so 1080p is only for the TV.
    out.push_back({"Quality", false, nullptr});
    for (const int height : {1080, 720}) {
        const auto choose = [this, docked, height] {
            if (!docked) return; // 720p already, and no reason to change the TV's
            settings_.dockedHeight = height;
            if (hooks_.saveSettings) hooks_.saveSettings(settings_);
        };
        const bool possible = docked || height == 720;
        out.push_back({std::to_string(height) + "p" + (possible ? "" : " (docked only)"),
                       possible && (wantedHeight() >= 1080) == (height == 1080),
                       possible ? std::function<void()>(choose) : nullptr, !possible});
    }
    return out;
}

// optionFocus_ counts only the lines that can be chosen.
void App::updateOptions(unsigned pressed, unsigned held) {
    if (pressed & ButtonB) {
        options_ = false;
        return;
    }
    auto lines = options();
    std::vector<std::string> names;
    std::vector<int> headings; // the first choice under each
    std::string heading;
    std::map<std::string, int> seen; // two tracks may have the same label
    for (const auto &line : lines) {
        if (line.choose) {
            const auto name = heading + "/" + line.label;
            names.push_back(name + "/" + std::to_string(seen[name]++));
        } else if (!line.disabled) {
            heading = line.label;
            headings.push_back(int(names.size()));
        }
    }
    lines.erase(std::remove_if(lines.begin(), lines.end(), [](const Option &o) { return !o.choose; }), lines.end());
    // Tracks are missing for a moment when the quality changes.
    const auto same = std::find(names.begin(), names.end(), optionName_);
    if (same != names.end()) optionFocus_ = int(same - names.begin());
    // Held, up and down go on by themselves: there can be over a hundred lines.
    if (pressed & (ButtonUp | ButtonDown)) optionsHeld_ = now_ + 0.4;
    else if ((held & (ButtonUp | ButtonDown)) && now_ >= optionsHeld_) {
        optionsHeld_ = now_ + 0.05;
        pressed |= held & (ButtonUp | ButtonDown);
    }
    if (pressed & ButtonUp) --optionFocus_;
    if (pressed & ButtonDown) ++optionFocus_;
    // L and R go from heading to heading.
    if (pressed & ButtonR) {
        const auto next = std::upper_bound(headings.begin(), headings.end(), optionFocus_);
        if (next != headings.end()) optionFocus_ = *next;
    }
    if (pressed & ButtonL) {
        const auto here = std::lower_bound(headings.begin(), headings.end(), optionFocus_);
        if (here != headings.begin()) optionFocus_ = *std::prev(here);
    }
    optionFocus_ = std::clamp(optionFocus_, 0, int(lines.size()) - 1);
    if (pressed || same != names.end() || optionName_.empty()) optionName_ = names[size_t(optionFocus_)];
    if (pressed & ButtonA) lines[size_t(optionFocus_)].choose();
}

} // namespace pp
