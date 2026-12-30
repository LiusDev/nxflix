// Lifecycle of one playback, independent of mpv. Used from the UI thread only.
#pragma once
#include <string>

#include "models.hpp"

namespace pp {

struct PlayerEvent {
    enum class Type { Loaded, Ended, Failed };
    Type type;
    long entry; // which load() this belongs to
    std::string message; // for Failed
};

class IPlayerBackend {
public:
    virtual ~IPlayerBackend() = default;
    // Starts loading and returns an id that later events carry. <= 0 on failure.
    virtual long load(const PlaybackSource &source) = 0;
    virtual void stop() = 0; // safe to call at any time
};

class PlaybackSession {
public:
    enum class State { Idle, Resolving, Loading, Playing, Failed };

    explicit PlaybackSession(IPlayerBackend &backend) : backend_(backend) {}
    ~PlaybackSession() { cancel(); }
    PlaybackSession(const PlaybackSession &) = delete;
    PlaybackSession &operator=(const PlaybackSession &) = delete;

    // Ends whatever is running and returns a ticket for the new attempt.
    // Pass it back with the result; results for older tickets are dropped.
    int begin();
    void resolved(int ticket, const PlaybackSource &source);
    void resolveFailed(int ticket, const std::string &message);
    void handle(const PlayerEvent &event);
    void fail(const std::string &message); // stops the player and shows message
    void cancel();

    State state() const { return state_; }
    const std::string &error() const { return error_; }
    const PlaybackSource &source() const { return source_; }

private:
    void release(State next);

    IPlayerBackend &backend_;
    State state_ = State::Idle;
    int ticket_ = 0;
    long entry_ = 0; // > 0 while the backend holds media
    std::string error_;
    PlaybackSource source_;
};

} // namespace pp
