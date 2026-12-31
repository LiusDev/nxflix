// Fingers on the console's screen. While a screen is drawn, it says what can be
// tapped and dragged; end() then finds what the finger does to it. No libnx, so
// tests can drive it on a PC.
#pragma once
#include <functional>
#include <vector>

namespace pp {

// One finger, on the 1280x720 canvas of ui_draw.hpp.
struct Touch {
    bool down = false;
    float x = 0, y = 0;
};

class TouchInput {
public:
    enum class Axis { X, Y };
    using Action = std::function<void()>;
    using Move = std::function<void(float)>;
    struct Target {
        float x, y, w, h;
        Action tap, hold; // either may be empty
        bool plain;       // shows nothing while a finger is on it
        bool has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
    };

    // Before drawing: forgets what the last frame drew.
    void begin(const Touch &touch, double now, float elapsed);
    // Later ones lie on top of earlier ones.
    void target(float x, float y, float w, float h, Action tap, Action hold = {}, bool plain = false);
    // `by` gets the way the finger went, and goes on for a while after it lifts.
    // With `released`, that gets the speed instead. `key` tells areas apart from
    // frame to frame.
    void area(float x, float y, float w, float h, Axis axis, const void *key, Move by, Move released = {});
    // Follows the finger from the moment it comes down; `to` gets its x.
    void slider(float x, float y, float w, float h, Move to);
    // Covers everything drawn so far; a tap beside what comes on top does `tap`.
    void cover(Action tap = {});
    // After drawing.
    void end();

    bool down() const { return touch_.down && !ignored_; }
    float x() const { return startX_; } // where the finger came down
    bool moving(const void *key) const { return key == key_; }
    const Target *pressed() const; // to be shown as such
    const std::vector<Target> &targets() const { return targets_; }

private:
    struct Area {
        float x, y, w, h;
        Axis axis;
        const void *key;
        Move by, released;
    };
    struct Slider {
        float x, y, w, h;
        Move to;
    };
    const Target *targetAtStart() const;
    const Area *moved() const; // the one that key_ names, if it is still there

    std::vector<Target> targets_;
    std::vector<Area> areas_;
    std::vector<Slider> sliders_;
    Touch touch_;
    bool before_ = false;  // down in the last frame
    bool ignored_ = false; // until it lifts
    bool sliding_ = false, dragging_ = false;
    bool spent_ = false; // no tap when it lifts
    float startX_ = 0, startY_ = 0, lastX_ = 0, lastY_ = 0;
    double now_ = 0, since_ = 0, movedAt_ = 0;
    float elapsed_ = 0, speed_ = 0;
    const void *key_ = nullptr;
};

} // namespace pp
