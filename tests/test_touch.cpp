// What a finger does: tap, hold, drag, fling, slide along a bar.
#include "../src/platform/touch.hpp"

#include "check.hpp"

using namespace pp;

int main() {
    TouchInput input;
    int below = 0, above = 0, held = 0, released = 0;
    float moved = 0, along = 0, bar = -1, speed = 0;
    bool covered = false, listed = true;
    double now = 0;
    const int key = 0, other = 0;
    auto frame = [&](Touch touch, float elapsed = 1.0f / 60) {
        now += elapsed;
        input.begin(touch, now, elapsed);
        input.target(0, 0, 400, 400, [&] { ++below; });
        input.target(100, 100, 100, 100, [&] { ++above; }, [&] { ++held; });
        if (listed) input.area(0, 0, 400, 400, TouchInput::Axis::Y, &key, [&](float by) { moved += by; });
        input.area(0, 0, 400, 400, TouchInput::Axis::X, &other, [&](float by) { along += by; }, [&](float s) { ++released, speed = s; });
        input.slider(0, 600, 400, 50, [&](float x) { bar = x; });
        if (covered) input.cover();
        input.end();
    };
    auto lift = [&] { frame({}); };
    auto rest = [&](int frames) {
        for (int i = 0; i < frames; ++i) frame({});
    };

    // The topmost target takes the tap, once, when the finger lifts
    frame({true, 150, 150});
    frame({true, 155, 152}); // no finger is quite still
    CHECK(above == 0);
    lift();
    rest(3);
    CHECK(above == 1 && below == 0 && moved == 0);
    frame({true, 20, 20});
    lift();
    CHECK(above == 1 && below == 1);
    frame({true, 900, 20}); // nothing there
    lift();
    CHECK(above == 1 && below == 1);

    // Held: that, and no tap after it. Without anything for it, still a tap.
    for (int i = 0; i < 60; ++i) frame({true, 150, 150});
    CHECK(held == 1);
    lift();
    CHECK(held == 1 && above == 1);
    for (int i = 0; i < 60; ++i) frame({true, 20, 20});
    CHECK(input.pressed());
    lift();
    CHECK(held == 1 && below == 2);

    // A drag moves the list by as much as the finger, and does not tap
    frame({true, 150, 150});
    for (int i = 1; i <= 20; ++i) frame({true, 150, 150.0f + float(i) * 10});
    CHECK(moved >= 180 && moved <= 200 && along == 0 && input.moving(&key) && !input.pressed());
    for (int i = 0; i < 10; ++i) frame({true, 150, 350}); // it comes to rest there
    const float stopped = moved;
    lift();
    rest(30);
    CHECK(moved == stopped && above == 1 && held == 1);
    // Flung, it goes on and slows down; a tap stops it and does no more
    auto fling = [&] {
        frame({true, 150, 350});
        for (int i = 1; i <= 10; ++i) frame({true, 150, 350.0f - float(i) * 20});
        moved = 0;
        lift();
        rest(10);
    };
    fling();
    CHECK(moved < -100);
    frame({true, 150, 150});
    const float caught = moved;
    lift();
    rest(20);
    CHECK(moved == caught && above == 1);
    fling();
    rest(200);
    CHECK(moved > -400 && !input.moving(&key));
    frame({true, 150, 150}); // at rest again
    lift();
    CHECK(above == 2);
    fling(); // a list that goes away takes its movement along
    listed = false;
    frame({});
    listed = true;
    const float gone = moved;
    rest(10);
    CHECK(moved == gone && !input.moving(&key));

    // The other direction belongs to the other area, which wants the speed
    frame({true, 50, 50});
    for (int i = 1; i <= 10; ++i) frame({true, 50.0f + float(i) * 20, 52});
    moved = 0;
    lift();
    CHECK(along > 150 && released == 1 && speed > 500);
    const float before = along;
    rest(10);
    CHECK(along == before && moved == 0);

    // A bar follows from the first moment, also outside of it, and keeps its last place
    frame({true, 30, 610});
    CHECK(bar == 30);
    frame({true, 300, 200});
    CHECK(bar == 300);
    lift();
    rest(3);
    CHECK(bar == 300 && above == 2 && along == before);

    // What lies under a dialog is out of reach
    covered = true;
    frame({true, 150, 150});
    lift();
    frame({true, 30, 610});
    lift();
    CHECK(above == 2 && below == 2 && bar == 300);
    covered = false;

    // A finger that was already down when the app came back does nothing
    frame({true, 150, 150}, 3);
    frame({true, 150, 150});
    CHECK(!input.down());
    lift();
    CHECK(above == 2);
    frame({true, 150, 150});
    lift();
    CHECK(above == 3);
    return report("touch");
}
