#include <catch2/catch_test_macros.hpp>

#include <array>
#include <functional>

#include "BodyPoses.h"
#include "platform/BodyGestures.h"

using namespace engine;
using test::jump_height;
using test::Player;

namespace {

constexpr std::int64_t kFrame = 16'666'667;

// Runs at 60 frames per second with a pose every second frame, as with a 30 Hz camera.
struct Rig {
    BodyGestures gestures;
    std::int64_t now = 1'000'000'000;
    int frame = 0;
    int jumps = 0, uses = 0, agains = 0;
    BodySignals before;

    void step(const Player* player) {
        now += kFrame;
        const bool camera = ++frame % 2 == 0;
        BodyPose pose;
        if (player != nullptr) pose = player->pose(now);
        gestures.update(camera && player != nullptr ? &pose : nullptr, now);
        const BodySignals& s = gestures.signals();
        jumps += s.jump && !before.jump;
        uses += s.use && !before.use;
        agains += s.again && !before.again;
        before = s;
    }
    void run(float seconds, const std::function<Player(float)>& motion) {
        const int frames = static_cast<int>(seconds * 60.0f);
        for (int i = 0; i < frames; ++i) {
            const Player p = motion(static_cast<float>(i) / 60.0f);
            step(&p);
        }
    }
    void hold(float seconds, const Player& p) {
        run(seconds, [&](float) { return p; });
    }
    void empty(float seconds) {
        for (int i = 0; i < static_cast<int>(seconds * 60.0f); ++i) step(nullptr);
    }
    void calibrate(const Player& p = {}) {
        hold(1.8f, p);
        REQUIRE(gestures.state() == BodyState::Ready);
    }
};

Player leaning(float degrees) {
    Player p;
    p.lean = degrees;
    return p;
}

}  // namespace

TEST_CASE("The player stands still to calibrate", "[body]") {
    Rig r;
    r.empty(0.5f);
    REQUIRE(r.gestures.state() == BodyState::Searching);
    r.hold(1.0f, {});
    REQUIRE(r.gestures.state() == BodyState::Calibrating);
    // Moving starts it again.
    r.run(2.0f, [](float t) { return leaning(12.0f * std::sin(t * 6.0f)); });
    REQUIRE(r.gestures.state() == BodyState::Calibrating);
    REQUIRE_FALSE(r.gestures.signals().any());
    r.calibrate();
}

TEST_CASE("Leaning walks and leaning more runs, with hysteresis", "[body]") {
    for (const float side : {1.0f, -1.0f}) {
        Rig r;
        r.calibrate();
        const int dir = side > 0.0f ? 1 : -1;
        const auto after = [&](float degrees) {
            r.hold(0.5f, leaning(side * degrees));
            return r.gestures.signals();
        };
        REQUIRE(after(6.0f).move == 0);
        REQUIRE(after(11.0f).move == dir);
        REQUIRE_FALSE(r.gestures.signals().run);
        REQUIRE(after(16.0f).run == false);
        REQUIRE(after(21.0f).run);
        REQUIRE(after(16.0f).run);
        REQUIRE(after(11.0f).run == false);
        REQUIRE(after(6.0f).move == dir);
        REQUIRE(after(3.0f).move == 0);
        REQUIRE(r.jumps + r.uses + r.agains == 0);
    }
}

TEST_CASE("The neutral lean is the player's own", "[body]") {
    Rig r;
    r.calibrate(leaning(5.0f));
    r.hold(1.0f, leaning(5.0f));
    REQUIRE(r.gestures.signals().move == 0);
    r.hold(0.5f, leaning(-5.0f));
    REQUIRE(r.gestures.signals().move == -1);
}

TEST_CASE("Noise makes no gestures", "[body]") {
    Rig r;
    r.calibrate();
    int n = 0;
    r.run(10.0f, [&](float) {
        ++n;
        Player p;
        p.lean = static_cast<float>((n * 7919) % 100) / 100.0f * 5.0f - 2.5f;
        p.rise = static_cast<float>((n * 104729) % 100) / 100.0f * 0.05f - 0.025f;
        REQUIRE_FALSE(r.gestures.signals().any());
        return p;
    });
    REQUIRE_FALSE(r.gestures.signals().any());
}

TEST_CASE("A jump is one held press", "[body]") {
    Rig r;
    r.calibrate();
    int held = 0;
    // Crouch, take off, land with bent knees, stand up.
    r.run(1.6f, [&](float t) {
        held += r.gestures.signals().jump;
        Player p;
        if (t < 0.3f) p.rise = -0.25f * std::sin(t / 0.3f * 3.14159f);
        else if (t < 0.8f) p.rise = jump_height(t - 0.3f);
        else if (t < 1.1f) p.rise = -0.2f * std::sin((t - 0.8f) / 0.3f * 3.14159f);
        return p;
    });
    REQUIRE(r.jumps == 1);
    REQUIRE(held >= 25);  // about 0.45 s
    REQUIRE(held <= 30);
    r.run(0.7f, [](float t) {
        Player p;
        p.rise = jump_height(t);
        return p;
    });
    REQUIRE(r.jumps == 2);
}

TEST_CASE("Crouching and standing up is not a jump", "[body]") {
    Rig r;
    r.calibrate();
    r.run(4.0f, [](float t) {
        Player p;
        p.rise = t < 0.3f ? -t : t < 3.0f ? -0.3f : t < 3.3f ? -0.3f + (t - 3.0f) : 0.0f;
        return p;
    });
    REQUIRE(r.jumps == 0);
}

TEST_CASE("A jump keeps the walk going although the body straightens", "[body]") {
    Rig r;
    r.calibrate();
    r.hold(0.5f, leaning(22.0f));
    REQUIRE(r.gestures.signals().run);
    r.run(0.45f, [&](float t) {
        Player p = leaning(t < 0.1f ? 22.0f : 0.0f);
        p.rise = jump_height(t);
        REQUIRE(r.gestures.signals().move == 1);
        return p;
    });
    REQUIRE(r.jumps == 1);
    REQUIRE(r.gestures.signals().run);
    r.hold(0.5f, {});
    REQUIRE(r.gestures.signals().move == 0);
}

TEST_CASE("A raised hand is used once, until it comes down", "[body]") {
    Rig r;
    r.calibrate();
    Player up;
    up.right_hand = true;
    r.hold(2.0f, up);
    REQUIRE(r.uses == 1);
    REQUIRE_FALSE(r.gestures.signals().use);
    r.hold(0.3f, {});
    r.hold(0.4f, up);
    REQUIRE(r.uses == 2);
    // The tilt of the raised arm does not start a walk.
    up.lean = 9.0f;
    r.hold(0.5f, up);
    REQUIRE(r.gestures.signals().move == 0);
    REQUIRE(r.agains == 0);
}

TEST_CASE("Arms that fly up in a jump use nothing", "[body]") {
    Rig r;
    r.calibrate();
    r.run(1.5f, [](float t) {
        Player p;
        p.rise = jump_height(t);
        p.left_hand = t > 0.1f && t < 0.8f;
        return p;
    });
    REQUIRE(r.jumps == 1);
    REQUIRE(r.uses == 0);
}

TEST_CASE("Both hands up for a second is again", "[body]") {
    Rig r;
    r.calibrate();
    Player up;
    up.left_hand = up.right_hand = true;
    r.hold(0.7f, up);
    REQUIRE(r.agains == 0);
    r.hold(0.8f, up);
    REQUIRE(r.agains == 1);
    REQUIRE(r.uses == 0);
}

TEST_CASE("Losing the player releases everything", "[body]") {
    Rig r;
    r.calibrate();
    r.hold(0.5f, leaning(22.0f));
    REQUIRE(r.gestures.signals().run);
    r.empty(0.15f);
    REQUIRE(r.gestures.signals().run);  // a missed detection is no loss
    r.empty(0.2f);
    REQUIRE_FALSE(r.gestures.signals().any());
    REQUIRE(r.gestures.state() == BodyState::Searching);
    r.hold(0.3f, {});
    REQUIRE(r.gestures.state() == BodyState::Ready);  // back soon: no new calibration
    r.empty(2.5f);
    r.hold(0.3f, {});
    REQUIRE(r.gestures.state() == BodyState::Calibrating);
}

TEST_CASE("The same person is followed", "[body]") {
    Player near, far;
    near.torso = 0.3f;
    near.x = 0.3f;
    far.torso = 0.2f;
    far.x = 1.0f;
    const std::array people{far.pose(0), near.pose(0)};
    REQUIRE(select_body(people, nullptr) == 1);
    REQUIRE(select_body(people, &people[0]) == 0);
    REQUIRE(select_body({}, &people[0]) == 0);  // nobody: size()
    REQUIRE(select_body(std::array{BodyPose{}}, nullptr) == 1);
}

TEST_CASE("Someone too near is seen but makes no gestures", "[body]") {
    BodyPose near = leaning(20.0f).pose(1'000'000'000);
    near[BodyJoint::LeftHip] = near[BodyJoint::RightHip] = {};
    REQUIRE(select_body(std::array{near}, nullptr) == 0);
    BodyGestures g;
    g.update(&near, near.captured_ns);
    REQUIRE(g.state() == BodyState::Searching);
    REQUIRE_FALSE(g.signals().any());
}
