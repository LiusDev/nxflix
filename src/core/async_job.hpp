// Runs one blocking provider call at a time off the UI thread.
#pragma once
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "provider.hpp"

namespace pp {

template <typename T>
class AsyncJob {
public:
    struct Result {
        std::optional<T> value;
        std::string error; // set when value is empty
    };

    AsyncJob() = default;
    AsyncJob(const AsyncJob &) = delete;
    AsyncJob &operator=(const AsyncJob &) = delete;
    ~AsyncJob() {
        cancel();
        for (auto &r : retired_) r.thread.join();
    }

    // Replaces a job that is still running; its result is discarded.
    void start(std::function<T(const CancelFlag &)> work) {
        cancel();
        reap();
        auto shared = std::make_shared<Shared>();
        std::thread thread([shared, work = std::move(work)] {
            try {
                shared->result.value = work(shared->cancel);
            } catch (const std::exception &e) {
                shared->result.error = e.what();
            }
            shared->done = true;
        });
        current_ = Running{std::move(thread), std::move(shared)};
    }

    bool running() const { return current_.has_value(); }

    // Returns the result once, then nullopt.
    std::optional<Result> poll() {
        if (!current_ || !current_->shared->done) return std::nullopt;
        current_->thread.join();
        auto result = std::move(current_->shared->result);
        current_.reset();
        return result;
    }

    // Never blocks: the thread winds down on its own and is joined later.
    void cancel() {
        if (!current_) return;
        current_->shared->cancel = true;
        retired_.push_back(std::move(*current_));
        current_.reset();
    }

private:
    struct Shared {
        CancelFlag cancel{false};
        std::atomic_bool done{false};
        Result result;
    };
    struct Running {
        std::thread thread;
        std::shared_ptr<Shared> shared;
    };

    void reap() {
        for (size_t i = 0; i < retired_.size();) {
            if (retired_[i].shared->done) {
                retired_[i].thread.join();
                retired_.erase(retired_.begin() + long(i));
            } else {
                ++i;
            }
        }
    }

    std::optional<Running> current_;
    std::vector<Running> retired_;
};

} // namespace pp
