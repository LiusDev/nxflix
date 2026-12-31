// The UI, for buttons and fingers: home, lists, details, playback. Uses ImGui's draw
// lists but no libnx, so tests can drive it on a PC.
#pragma once
#include <atomic>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "../core/async_job.hpp"
#include "../core/catalog.hpp"
#include "../core/history.hpp"
#include "../core/my_list.hpp"
#include "../core/playback_session.hpp"
#include "../core/provider.hpp"
#include "../core/settings.hpp"
#include "../core/update.hpp"
#include "image_cache.hpp"
#include "mpv_player.hpp"
#include "touch.hpp"

namespace pp {

enum Button : unsigned {
    ButtonA = 1 << 0,
    ButtonB = 1 << 1,
    ButtonX = 1 << 2,
    ButtonY = 1 << 3,
    ButtonL = 1 << 4,
    ButtonR = 1 << 5,
    ButtonLeft = 1 << 6,
    ButtonRight = 1 << 7,
    ButtonPlus = 1 << 8,
    ButtonUp = 1 << 9,
    ButtonDown = 1 << 10,
    ButtonMinus = 1 << 11,
};

class App {
public:
    struct Hooks {
        std::function<std::string()> askSearchText; // "" = cancelled
        std::function<int()> maxHeight;             // tallest variant to request now
        std::function<void(const Settings &)> saveSettings;
        std::function<void(const History &)> saveHistory = {};
        // Updating; without checkUpdate there is none. Both run off the UI
        // thread and may throw ProviderError.
        std::function<std::optional<Release>(const CancelFlag &)> checkUpdate = {};
        std::function<void(const Release &, std::atomic_int &percent, const CancelFlag &)> downloadUpdate = {};
        std::optional<UpdateRecord> news = {}; // shown once, after an update
        std::function<void()> newsSeen = {};
        std::string version = {};
        std::function<void(const MyList &)> saveList = {};
        // Whether the server has refused the stream being played; asking clears it.
        std::function<bool()> refused = {};
    };

    // Without `images`, titles are shown on plain tiles.
    App(IMediaProvider &provider, MpvPlayer &player, Hooks hooks, Settings settings = {}, ImageCache *images = nullptr,
        History history = {}, MyList list = {});
    ~App(); // keeps the place in the title that is playing

    // Call between ImGui::NewFrame() and ImGui::Render().
    void frame(unsigned pressed, unsigned held = 0, const Touch &touch = {});
    const TouchInput &touch() const { return touch_; }

    bool exitRequested() const { return exit_; }
    bool updateReady() const { return updateReady_; } // downloaded; install it after the exit
    PlaybackSession::State playback() const { return session_.state(); }
    bool keepAwake() const; // the user watches without touching a button

private:
    enum class Tab { Home, Movies, Series, Genres };

    // A row of cards: which one has focus, and how far it is scrolled.
    struct Shelf {
        int focus = 0;
        float scroll = 0;
    };
    // Titles in a grid, loaded page by page.
    struct Grid {
        CatalogQuery query;
        std::string title;
        std::vector<MediaSummary> items;
        bool loaded = false, more = false;
        int focus = 0;
        float scroll = 0;
        std::string error;
        AsyncJob<CatalogPage> job;
    };
    // One opened title. Related titles open on top of it.
    struct Details {
        MediaDetails media; // only the summary until loaded
        bool loaded = false;
        std::string error;
        double failedAt = 0;
        int season = 0, row = 0; // indexes into seasonsOf() and detailRows()
        float scroll = 0;
        Shelf episodes, related;
        int button = 0; // in the Play row
        std::string lastEpisode; // the episode last played
    };
    enum class DetailRow { Play, Seasons, Episodes, Related };

    // Input and data (app.cpp)
    void update(unsigned pressed, unsigned held);
    // What fingers can do on the screen being drawn. A tap puts the focus on
    // something and presses a button, which the next frame handles.
    void onTap(float x, float y, float w, float h, unsigned button, const std::function<void()> &focus = {}, unsigned hold = 0);
    void onDrag(float x, float y, float w, float h, TouchInput::Axis axis, float &scroll, float most, std::function<void()> refocus);
    void tapFilm();
    void scrub(double part); // of the film's length
    void pollUpdate();
    bool dialogOpen() const { return hooks_.news || release_; }
    void updateDialog(unsigned pressed, unsigned held);
    void loadHome();
    void loadGrid(Grid &grid, bool restart);
    void showTab(Tab tab);
    void loadGenreShelf(); // the next one on Home, when the focus comes near
    void updateOwnRows();  // "Continue watching" and "My list", first on Home
    const History::Going *goingInFocus() const; // on Home, if it is on screen
    void resume(const History::Going &going, bool fromStart);
    void toggleList(const MediaSummary &title);
    void refreshSaved();
    static void pointAt(Details &details, const std::string &episode);
    static bool canPlay(const Details &details) {
        return details.media.summary.type != MediaType::Series || !details.media.episodes.empty();
    }
    bool search(); // false = cancelled at the system keyboard
    void showResults(const std::string &query);
    void openTitle(const MediaSummary &title);
    void loadDetails();
    void play(const std::string &episodeId, bool fromStart = false);
    void preload();
    void prefetchLists();
    void startSource(PlaybackSource source);
    void load(const PlaybackSource &source);
    void nextSource();
    void resolveAgain(int firstSource);
    const History::Place *placeOf(const std::string &episodeId) const; // in the title on screen
    void trackPlace();
    void savePlace();
    void pollJobs();
    void pollGrid(Grid &grid);
    Grid *grid(); // the one on screen, if any
    static std::vector<DetailRow> detailRows(const Details &details);
    std::string episodeToPlay(const Details &details) const;

    void updateBrowsing(unsigned pressed);
    void updateSettings(unsigned pressed);
    void closeSettings();
    void updateDetails(unsigned pressed);
    void updatePlayback(unsigned pressed, unsigned held);
    void updateSeek(unsigned pressed, unsigned held);
    void updateOptions(unsigned pressed, unsigned held);
    void updateEpisodes(unsigned pressed);
    unsigned repeated(unsigned pressed, unsigned held);
    void playbackEnded();
    void updateUpNext(unsigned pressed);
    const Episode *nextInCredits() const; // while the end of an episode plays
    bool hasEpisodes() const; // to choose from while one plays
    void playEpisode(const std::string &episode); // in place of the one that plays
    void replaySubtitles(double from);
    void endReplay();
    void followScreenHeight();
    void switchStream();
    void chooseAudio(const AudioTrackInfo &audio);
    int wantedHeight() const; // the screen's, or less if the user chose so
    void rejectSoftwareHevc();

    // One line of the options menu; without an action it is a heading.
    struct Option {
        std::string label;
        bool selected = false;
        std::function<void()> choose;
        bool disabled = false; // shown, but cannot be chosen
    };
    std::vector<Option> options();
    // What can be done with the title in focus on a shelf or in a grid.
    void openMenu(const MediaSummary &title, const History::Going *going, std::function<void()> reload);
    void updateMenu(unsigned pressed);
    void drawMenu();

    // One line of the settings page.
    struct Setting {
        std::string label, value, help;
        std::function<void(int)> change; // by -1 or 1; may be empty
        std::function<void()> press = {}; // instead of a change by 1
    };
    std::vector<Setting> settings();

    // Drawing (app_view.cpp)
    void drawUpdate();
    void drawNews();
    void drawSplash();
    bool splashDone();
    void drawBackdrop(const MediaSummary *title, float x, float y, float w, float h, float end, float strength);
    void drawCard(const MediaSummary &title, float x, float y, float w, bool focused, const History::Going *going = nullptr);
    void drawShelf(const std::string &heading, const std::vector<MediaSummary> &items, Shelf &shelf, float y, bool focused, bool ranked = false,
                   const std::vector<History::Going> *going = nullptr, std::function<void()> focusRow = {});
    void drawTopBar();
    void drawBrowsing();
    void drawHome();
    void drawGrid(Grid &grid);
    void drawGenres();
    void drawSettings();
    void drawEpisodes(Details &details, const Episodes &episodes, float &y, bool focused);
    void drawDetails();
    void drawOpening();
    void drawPlayback();
    void drawOptions();
    void drawEpisodePanel();
    void drawUpNext();
    void drawHints(const std::vector<std::pair<const char *, const char *>> &hints, float alpha = 1);
    void drawBack(float y); // for fingers, where no hint says how to leave
    void slide(float &value, float target) const; // moves smoothly, over some frames

    IMediaProvider &provider_;
    MpvPlayer &player_;
    Hooks hooks_;
    ImageCache *images_;
    Settings settings_;
    double now_ = 0;
    TouchInput touch_;
    bool byTouch_ = false; // rather than with buttons, most recently
    unsigned tapped_ = 0;  // buttons
    double filmTapped_ = -1; // when, and on which side: -1, 0 or 1
    int filmSide_ = 0;
    bool exit_ = false;
    std::optional<Release> release_; // newer than this one, and not put off
    bool updateReady_ = false;
    std::atomic_int updatePercent_{0};
    std::string updateError_;
    std::string updateNote_; // how the last check went, on the settings page
    bool settingsOpen_ = false;
    int settingFocus_ = 0;
    Settings settingsBefore_; // when the page was opened
    float newsScroll_ = 0, newsRoom_ = 0; // how far the notes are, and can be, scrolled
    double navRepeat_ = 0;

    bool splash_ = true;
    double splashSince_ = -1, homeSince_ = -1, splashEnded_ = -1;
    float splashBar_ = 0;

    Tab tab_ = Tab::Home;
    bool barFocused_ = false; // on the tabs, above the content
    HomePage home_;
    std::string homeError_;
    int homeRow_ = 0;
    float homeScroll_ = 0;
    std::vector<Shelf> homeShelves_;
    Grid movies_, series_, genre_, results_;
    bool genreOpen_ = false, resultsOpen_ = false;
    std::vector<Genre> genres_;
    std::vector<std::string> shelfGenres_; // still to be added to Home, next one last

    int genreFocus_ = 0;
    float genreScroll_ = 0;
    std::deque<Details> opened_; // the last one is on screen

    // The picture behind the UI follows the focus, once it rests.
    std::string backdropWanted_, backdrop_, backdropBefore_;
    double backdropWantedSince_ = 0, backdropSince_ = 0;

    bool options_ = false;
    int optionFocus_ = 0;
    std::string optionName_; // heading and label in focus: lines above come and go
    float optionScroll_ = 0;
    History history_;
    MyList list_;
    std::vector<History::Going> going_; // the first row on Home
    bool ownRowsStale_ = false;
    std::deque<std::string> refresh_; // saved titles to ask the server about
    bool savedChanged_ = false;
    struct Menu {
        MediaSummary title;
        std::vector<Option> lines;
        int focus = 0;
    };
    std::optional<Menu> menu_;

    bool episodesOpen_ = false; // the list on top of the film
    // Shown between two episodes.
    struct UpNext {
        std::string episode;
        double since = 0;
        bool ask = false; // too many in a row: wait for the user
    };
    static constexpr double countdown = 8; // seconds
    std::optional<UpNext> upNext_;
    int unattended_ = 0; // episodes started by themselves since the last button
    // Tracks picked by hand, for the other episodes of the title.
    struct Picked {
        std::string title;
        std::optional<AudioTrackInfo> audio;
        std::optional<SubtitleTrackInfo> subtitle; // id -1 = off
    } picked_;
    double replayUntil_ = -1; // subtitles are on for now, up to this place

    History::Place place_; // now, in what is playing
    double resumeAt_ = 0, placeSaved_ = 0;
    bool wasPlaying_ = false, wasPaused_ = false;

    // The bar and the hints on top of the film. Up hides them, also while paused.
    bool controlsWanted() const;
    bool controlsHidden_ = false; // until the next button, or until they would go anyway
    double overlayUntil_ = 0, softwareHevcSince_ = -1;

    // Seeking: the target moves while buttons are held; mpv seeks afterwards.
    double seekTarget_ = -1; // -1 = none; kept until mpv gets there
    bool seekPending_ = false;
    double seekChanged_ = 0, seekRepeat_ = 0, holdStarted_ = 0;

    // Docking changes the tallest variant worth playing.
    int playHeight_ = 0;
    double heightChanged_ = -1;
    bool refused_ = false;   // one of the title's sources, since Play was pressed
    bool reopened_ = false;  // the stream failed to open once, and was asked for again
    int boost_ = 0;          // dB, as set in the player
    bool switching_ = false; // playJob_ looks for another quality or audio; playback goes on
    AudioTrackInfo audioChoice_; // from PlaybackSource::audio; empty = by language
    double optionsHeld_ = 0;     // when a held direction moves the menu's focus again

    // Destroyed first, in reverse order: the jobs join, then the session stops.
    PlaybackSession session_;
    int ticket_ = 0;
    AsyncJob<HomePage> homeJob_;
    AsyncJob<std::vector<Genre>> genresJob_;
    AsyncJob<std::vector<MediaSummary>> genreShelfJob_;
    AsyncJob<MediaDetails> detailsJob_, refreshJob_;
    AsyncJob<PlaybackSource> playJob_;
    // What Play would start, resolved while the title's page is open. It uses
    // playJob_, so that the stream proxy never prepares two streams at a time.
    struct Preload {
        std::string title, episode;
        int height = 0;
        double since = 0; // when it was pointed at, later when it was resolved
        bool started = false, failed = false, refused = false;
        std::optional<PlaybackSource> source;
    } preload_;
    AsyncJob<std::optional<Release>> updateJob_;
    AsyncJob<bool> downloadJob_;
};

// Shown instead of the app when config.json is unusable.
void drawConfigErrors(const std::string &path, const std::vector<std::string> &errors);

} // namespace pp
