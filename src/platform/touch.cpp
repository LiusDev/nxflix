#include "touch.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace pp {
namespace {
constexpr float slop = 16;       // a finger that goes less far taps
constexpr double holdTime = 0.5; // seconds
constexpr float slowing = 4, slowest = 40, fastest = 6000;

template <class T> const T *topmost(const std::vector<T> &all, float x, float y) {
    for (auto it = all.rbegin(); it != all.rend(); ++it)
        if (x >= it->x && x < it->x + it->w && y >= it->y && y < it->y + it->h) return &*it;
    return nullptr;
}
} // namespace

void TouchInput::begin(const Touch &touch, double now, float elapsed) {
    before_ = touch_.down;
    touch_ = touch;
    if (!touch.down && before_) { // where it was last
        touch_.x = lastX_;
        touch_.y = lastY_;
    }
    now_ = now;
    elapsed_ = std::max(elapsed, 0.001f);
    // The system keyboard stops the app; a finger still on its last key means nothing here.
    if (touch.down && !before_) ignored_ = elapsed > 0.25f;
    targets_.clear();
    areas_.clear();
    sliders_.clear();
}

void TouchInput::target(float x, float y, float w, float h, Action tap, Action hold, bool plain) {
    if (w > 0 && h > 0) targets_.push_back({x, y, w, h, std::move(tap), std::move(hold), plain});
}

void TouchInput::area(float x, float y, float w, float h, Axis axis, const void *key, Move by, Move released) {
    areas_.push_back({x, y, w, h, axis, key, std::move(by), std::move(released)});
}

void TouchInput::slider(float x, float y, float w, float h, Move to) { sliders_.push_back({x, y, w, h, std::move(to)}); }

void TouchInput::cover(Action tap) {
    targets_.clear();
    areas_.clear();
    sliders_.clear();
    target(0, 0, 1280, 720, std::move(tap), {}, true);
}

const TouchInput::Target *TouchInput::targetAtStart() const { return topmost(targets_, startX_, startY_); }

const TouchInput::Area *TouchInput::moved() const {
    for (const auto &area : areas_)
        if (key_ && area.key == key_) return &area;
    return nullptr;
}

const TouchInput::Target *TouchInput::pressed() const {
    if (!down() || !before_ || spent_ || sliding_ || dragging_ || now_ - since_ < 0.06) return nullptr;
    const auto *found = targetAtStart();
    return found && found->tap && !found->plain ? found : nullptr;
}

void TouchInput::end() {
    if (!touch_.down && !before_) { // no finger: what was flung slows down
        const auto *area = moved();
        if (!area || std::fabs(speed_) < slowest) {
            key_ = nullptr;
            return;
        }
        area->by(speed_ * elapsed_);
        speed_ *= std::exp(-slowing * elapsed_);
        return;
    }
    if (ignored_) return;
    if (touch_.down && !before_) {
        spent_ = key_ != nullptr; // it only stops what was still moving
        key_ = nullptr;
        speed_ = 0;
        dragging_ = false;
        startX_ = lastX_ = touch_.x;
        startY_ = lastY_ = touch_.y;
        since_ = movedAt_ = now_;
        sliding_ = topmost(sliders_, startX_, startY_) != nullptr;
    }
    if (sliding_) {
        // Lifting is no move. If the bar is gone, so is what the finger wanted.
        if (const auto *slider = topmost(sliders_, startX_, startY_); slider && touch_.down) slider->to(touch_.x);
        lastX_ = touch_.x;
        lastY_ = touch_.y;
        return;
    }
    if (touch_.down) {
        const float dx = touch_.x - startX_, dy = touch_.y - startY_;
        if (!dragging_ && std::hypot(dx, dy) > slop) {
            dragging_ = true;
            const auto axis = std::fabs(dx) > std::fabs(dy) ? Axis::X : Axis::Y;
            auto fitting = areas_;
            fitting.erase(std::remove_if(fitting.begin(), fitting.end(), [&](const Area &a) { return a.axis != axis; }), fitting.end());
            if (const auto *area = topmost(fitting, startX_, startY_)) key_ = area->key;
        } else if (dragging_) {
            if (const auto *area = moved()) {
                const float by = area->axis == Axis::X ? touch_.x - lastX_ : touch_.y - lastY_;
                speed_ += (std::clamp(by / elapsed_, -fastest, fastest) - speed_) * 0.4f;
                if (by != 0) {
                    movedAt_ = now_;
                    area->by(by);
                }
            }
        } else if (const auto *held = targetAtStart(); !spent_ && now_ - since_ > holdTime && held && held->hold) {
            spent_ = true;
            const auto hold = held->hold;
            hold();
        }
        lastX_ = touch_.x;
        lastY_ = touch_.y;
        return;
    }
    // It has lifted.
    if (dragging_) {
        dragging_ = false;
        if (now_ - movedAt_ > 0.08) speed_ = 0; // it had come to rest
        if (const auto *area = moved(); area && area->released) {
            area->released(speed_);
            key_ = nullptr;
        }
        return;
    }
    if (const auto *found = spent_ ? nullptr : targetAtStart(); found && found->tap) {
        const auto tap = found->tap;
        tap();
    }
}

} // namespace pp
