#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <functional>

#include "BodyPoses.h"
#include "platform/BodyActions.h"
#include "platform/BodyGestures.h"

using namespace engine;
using test::jump_height;
using test::Player;

namespace {

constexpr std::int64_t kPose = 33'333'333;

Player leaning(float degrees) {
    Player p;
    p.lean = degrees;
    return p;
}
Player hands(bool left, bool right) {
    Player p;
    p.left_hand = left;
    p.right_hand = right;
    return p;
}
void record(BodyActions& actions, BodyAction a, const Player& p) { actions[static_cast<std::size_t>(a)] = p.pose(0); }

struct Rig {
    BodyGestures gestures;
    std::int64_t now = 1'000'000'000;
    int jumps = 0, uses = 0, agains = 0;
    BodySignals before;

    explicit Rig(const BodyActions& actions) {
        gestures.set_actions(actions);
        hold(1.8f, {});
        REQUIRE(gestures.state() == BodyState::Ready);
    }
    void run(float seconds, const std::function<Player(float)>& motion) {
        for (int i = 0; i < static_cast<int>(seconds * 30.0f); ++i) {
            now += kPose;
            const BodyPose pose = motion(static_cast<float>(i) / 30.0f).pose(now);
            gestures.update(&pose, now);
            const BodySignals& s = gestures.signals();
            jumps += s.jump && !before.jump;
            uses += s.use && !before.use;
            agains += s.again && !before.again;
            before = s;
        }
    }
    void hold(float seconds, const Player& p) {
        run(seconds, [&](float) { return p; });
    }
    const BodySignals& signals() const { return gestures.signals(); }
};

}  // namespace

TEST_CASE("A pose is the same anywhere in the picture", "[body]") {
    Player far = hands(true, false);
    far.torso = 0.15f;
    far.x = 0.3f;
    REQUIRE(body_difference(hands(true, false).pose(0), far.pose(0)) < 0.01f);
    REQUIRE(body_difference(hands(true, false).pose(0), hands(false, true).pose(0)) > 2.0f);
    REQUIRE(body_difference(leaning(0.0f).pose(0), leaning(4.0f).pose(0)) < 1.0f);
    REQUIRE(body_difference(leaning(0.0f).pose(0), leaning(14.0f).pose(0)) > 1.0f);
    BodyPose no_hips = Player{}.pose(0);
    no_hips[BodyJoint::LeftHip].confidence = 0.0f;
    REQUIRE(std::isinf(body_difference(no_hips, Player{}.pose(0))));
}

TEST_CASE("A recorded pose replaces the gesture of its action", "[body]") {
    BodyActions actions;
    record(actions, BodyAction::WalkRight, hands(false, true));
    Rig r(actions);
    r.hold(1.0f, hands(false, true));
    REQUIRE(r.signals().move == 1);
    REQUIRE_FALSE(r.signals().run);
    REQUIRE(r.uses == 0);  // that hand walks now
    r.hold(0.5f, {});
    REQUIRE(r.signals().move == 0);
    REQUIRE(r.uses == 0);
    r.hold(0.5f, leaning(12.0f));
    REQUIRE(r.signals().move == 0);
    // Without a pose: as before.
    r.hold(0.5f, leaning(-12.0f));
    REQUIRE(r.signals().move == -1);
    r.hold(0.5f, {});
    r.hold(0.5f, hands(true, false));
    REQUIRE(r.uses == 1);
}

TEST_CASE("Recorded walking and running are told apart", "[body]") {
    BodyActions actions;
    record(actions, BodyAction::WalkRight, leaning(10.0f));
    record(actions, BodyAction::RunRight, leaning(24.0f));
    record(actions, BodyAction::WalkLeft, leaning(-10.0f));
    Rig r(actions);
    r.hold(0.5f, leaning(11.0f));
    REQUIRE((r.signals().move == 1 && !r.signals().run));
    r.hold(0.5f, leaning(22.0f));
    REQUIRE((r.signals().move == 1 && r.signals().run));
    r.hold(0.5f, leaning(-9.0f));
    REQUIRE((r.signals().move == -1 && !r.signals().run));
    r.hold(0.5f, {});
    REQUIRE(r.signals().move == 0);
}

TEST_CASE("Standing with noise is no recorded pose", "[body]") {
    BodyActions actions;
    record(actions, BodyAction::WalkRight, leaning(10.0f));
    record(actions, BodyAction::Jump, hands(true, true));
    record(actions, BodyAction::Use, hands(false, true));
    Rig r(actions);
    r.run(5.0f, [&](float t) {
        REQUIRE(r.signals().move == 0);
        return leaning(2.5f * std::sin(t * 9.0f));
    });
    REQUIRE((r.jumps == 0 && r.uses == 0 && r.agains == 0));
}

TEST_CASE("Recorded buttons press once per pose", "[body]") {
    BodyActions actions;
    record(actions, BodyAction::Jump, hands(true, true));
    record(actions, BodyAction::Use, hands(true, false));
    record(actions, BodyAction::Again, hands(false, true));
    Rig r(actions);
    r.hold(2.0f, hands(true, true));
    REQUIRE((r.jumps == 1 && r.uses == 0 && r.agains == 0));
    r.hold(0.4f, {});
    r.hold(2.0f, hands(true, false));
    REQUIRE((r.jumps == 1 && r.uses == 1 && r.agains == 0));
    r.hold(0.4f, {});
    r.hold(0.8f, hands(false, true));
    REQUIRE(r.agains == 0);
    r.hold(1.0f, hands(false, true));
    REQUIRE((r.jumps == 1 && r.uses == 1 && r.agains == 1));
}

TEST_CASE("A jump keeps a recorded run going", "[body]") {
    BodyActions actions;
    record(actions, BodyAction::RunRight, hands(false, true));
    Rig r(actions);
    r.hold(0.5f, hands(false, true));
    REQUIRE(r.signals().run);
    // A real jump, with the arms anywhere.
    r.run(0.45f, [&](float t) {
        Player p = t < 0.1f ? hands(false, true) : hands(true, true);
        p.rise = jump_height(t);
        REQUIRE((r.signals().move == 1 && r.signals().run));
        return p;
    });
    REQUIRE(r.jumps == 1);

    // A jump pose.
    record(actions, BodyAction::Jump, hands(true, true));
    Rig q(actions);
    q.hold(0.5f, hands(false, true));
    q.hold(0.3f, hands(true, true));
    REQUIRE(q.jumps == 1);
    REQUIRE((q.signals().move == 1 && q.signals().run));
    q.hold(1.0f, hands(true, true));
    REQUIRE((q.jumps == 1 && q.signals().move == 0));
}
