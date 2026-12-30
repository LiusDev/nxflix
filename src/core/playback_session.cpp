#include "playback_session.hpp"

namespace pp {

void PlaybackSession::release(State next) {
    ++ticket_; // invalidates a resolve in flight
    if (entry_ > 0) {
        entry_ = 0; // first, so events caused by stop() are already stale
        backend_.stop();
    }
    source_ = {};
    error_.clear();
    state_ = next;
}

int PlaybackSession::begin() {
    release(State::Resolving);
    return ticket_;
}

void PlaybackSession::resolved(int ticket, const PlaybackSource &source) {
    if (ticket != ticket_ || state_ != State::Resolving) return;
    source_ = source;
    entry_ = backend_.load(source_);
    if (entry_ > 0)
        state_ = State::Loading;
    else
        fail("The player could not open this stream.");
}

void PlaybackSession::resolveFailed(int ticket, const std::string &message) {
    if (ticket == ticket_ && state_ == State::Resolving) fail(message);
}

void PlaybackSession::handle(const PlayerEvent &event) {
    if (entry_ <= 0 || event.entry != entry_) return;
    switch (event.type) {
    case PlayerEvent::Type::Loaded:
        if (state_ == State::Loading) state_ = State::Playing;
        break;
    case PlayerEvent::Type::Ended:
        release(State::Idle);
        break;
    case PlayerEvent::Type::Failed:
        fail(event.message);
        break;
    }
}

void PlaybackSession::fail(const std::string &message) {
    const std::string copy = message; // may alias error_, which release() clears
    release(State::Failed);
    error_ = copy;
}

void PlaybackSession::cancel() { release(State::Idle); }

} // namespace pp
