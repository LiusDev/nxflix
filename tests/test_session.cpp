#include <chrono>

#include "../src/core/async_job.hpp"
#include "../src/core/playback_session.hpp"
#include "check.hpp"

using namespace pp;
using State = PlaybackSession::State;
using Type = PlayerEvent::Type;

struct FakePlayer : IPlayerBackend {
    long nextEntry = 1;
    int loads = 0, stops = 0;
    bool holdsMedia = false, refuse = false;
    long load(const PlaybackSource &) override {
        ++loads;
        if (refuse) return 0;
        holdsMedia = true;
        return nextEntry++;
    }
    void stop() override {
        ++stops;
        holdsMedia = false;
    }
};

static PlaybackSource media() {
    PlaybackSource s;
    s.url = "http://h/x.m3u8";
    return s;
}

int main() {
    { // normal run to the end
        FakePlayer p;
        PlaybackSession s(p);
        s.resolved(s.begin(), media());
        CHECK(s.state() == State::Loading);
        s.handle({Type::Loaded, 1, ""});
        CHECK(s.state() == State::Playing && s.source().url == media().url);
        s.handle({Type::Ended, 1, ""});
        CHECK(s.state() == State::Idle && !p.holdsMedia && s.source().url.empty());
    }
    { // cancelled while resolving: the late result must not start the player
        FakePlayer p;
        PlaybackSession s(p);
        const int ticket = s.begin();
        s.cancel();
        s.resolved(ticket, media());
        s.resolveFailed(ticket, "late");
        CHECK(s.state() == State::Idle && p.loads == 0 && p.stops == 0 && s.error().empty());
    }
    { // cancelled while loading: stops once and ignores late events
        FakePlayer p;
        PlaybackSession s(p);
        s.resolved(s.begin(), media());
        s.cancel();
        CHECK(s.state() == State::Idle && p.stops == 1 && !p.holdsMedia);
        s.handle({Type::Loaded, 1, ""});
        s.handle({Type::Failed, 1, "aborted"});
        s.cancel();
        CHECK(s.state() == State::Idle && p.stops == 1);
    }
    { // cancelled while playing, then another title: old events do not touch it
        FakePlayer p;
        PlaybackSession s(p);
        s.resolved(s.begin(), media());
        s.handle({Type::Loaded, 1, ""});
        s.cancel();
        s.resolved(s.begin(), media());
        s.handle({Type::Ended, 1, ""});
        CHECK(s.state() == State::Loading && p.holdsMedia);
        s.handle({Type::Loaded, 2, ""});
        CHECK(s.state() == State::Playing);
    }
    { // starting over stops the current title and voids its ticket
        FakePlayer p;
        PlaybackSession s(p);
        const int first = s.begin();
        const int second = s.begin();
        s.resolved(first, media());
        CHECK(p.loads == 0);
        s.resolved(second, media());
        s.begin();
        CHECK(p.stops == 1 && s.state() == State::Resolving);
    }
    { // failures release the player and keep the message
        FakePlayer p;
        PlaybackSession s(p);
        s.resolved(s.begin(), media());
        s.handle({Type::Failed, 1, "broken"});
        CHECK(s.state() == State::Failed && s.error() == "broken" && p.stops == 1);
        s.fail(s.error());
        CHECK(s.error() == "broken");
        s.resolveFailed(s.begin(), "404");
        CHECK(s.state() == State::Failed && s.error() == "404" && p.loads == 1);
        p.refuse = true;
        s.resolved(s.begin(), media());
        CHECK(s.state() == State::Failed && p.stops == 1);
    }
    { // destruction during playback stops the player
        FakePlayer p;
        {
            PlaybackSession s(p);
            s.resolved(s.begin(), media());
        }
        CHECK(p.stops == 1 && !p.holdsMedia);
    }

    // AsyncJob
    using namespace std::chrono_literals;
    auto untilCancelled = [](std::atomic_bool &exited) {
        return [&exited](const CancelFlag &cancel) -> int {
            while (!cancel) std::this_thread::sleep_for(1ms);
            exited = true;
            throw ProviderError("Cancelled.");
        };
    };
    std::atomic_bool stopped{false}; // outlives the jobs that write to it
    {
        AsyncJob<int> job;
        auto wait = [&] {
            for (;; std::this_thread::sleep_for(1ms))
                if (auto r = job.poll()) return *r;
        };
        job.start([](const CancelFlag &) { return 7; });
        CHECK(wait().value == 7 && !job.running() && !job.poll());
        job.start([](const CancelFlag &) -> int { throw ProviderError("no"); });
        const auto r = wait();
        CHECK(!r.value && r.error == "no");
        job.start(untilCancelled(stopped));
        job.start([](const CancelFlag &) { return 8; }); // replaces, does not mix results
        CHECK(wait().value == 8);
        job.start(untilCancelled(stopped));
        job.cancel();
        CHECK(!job.running() && !job.poll());
    }
    std::atomic_bool exited{false};
    {
        AsyncJob<int> job;
        job.start(untilCancelled(exited));
    }
    CHECK(exited); // destructor cancelled and joined
    return report("session");
}
