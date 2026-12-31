#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>

#include "BodyPoses.h"
#include "platform/BodyControl.h"
#include "platform/Input.h"
#include "scene/Scene.h"
#include "scripting/ScriptHost.h"

using namespace engine;
using test::Player;

namespace {

constexpr std::int64_t kPose = 33'333'333;

// Stands 2 s, then leans to the right 1 s and raises a hand, from a recording.
struct Replay {
    std::filesystem::path path = std::filesystem::temp_directory_path() / "engine_body_replay_test.txt";
    BodyControl control;
    Input input;
    std::int64_t now = 5'000'000'000;

    Replay() {
        std::ofstream out(path);
        out << "# a comment\n";
        for (int i = 0; i < 110; ++i) {
            Player p;
            if (i >= 60 && i < 90) p.lean = 22.0f;
            if (i >= 100) p.right_hand = true;
            out << body_recording_line(p.pose(i * kPose), 0) << '\n';
        }
        out.close();
        BodyControl::Desc desc;
        desc.camera = false;
        desc.replay_path = path.string();
        control.configure(desc);
    }
    ~Replay() { std::filesystem::remove(path); }

    // Returns whether `button` went down on the way.
    bool advance(float seconds, bool real = false, bool focused = true, GamepadButton button = GamepadButton::West) {
        bool pressed = false;
        for (int i = 0; i < static_cast<int>(seconds * 60.0f); ++i) {
            now += kPose / 2;
            input.begin_frame();
            control.update(input, now, real, focused);
            pressed = pressed || input.gamepad_pressed(0, button);
        }
        return pressed;
    }
};

}  // namespace

TEST_CASE("Gestures reach the game as gamepad 0", "[body]") {
    Replay r;
    r.advance(0.1f);
    REQUIRE_FALSE(r.input.gamepad_connected(0));  // off until started
    REQUIRE(r.control.start());
    r.advance(1.9f);
    REQUIRE(r.input.gamepad_connected(0));
    REQUIRE(r.input.gamepad_axis(0, GamepadAxis::LeftX) == 0.0f);
    r.advance(0.8f);
    REQUIRE(r.input.gamepad_axis(0, GamepadAxis::LeftX) == 1.0f);
    REQUIRE(r.input.gamepad_axis(0, GamepadAxis::LeftTrigger) == 1.0f);
    REQUIRE(r.advance(0.9f));
    REQUIRE(r.input.gamepad_axis(0, GamepadAxis::LeftX) == 0.0f);
    r.control.stop();
    r.advance(0.1f);
    REQUIRE_FALSE(r.input.gamepad_connected(0));
    REQUIRE(r.control.pose() == nullptr);
}

TEST_CASE("Without focus the body does nothing", "[body]") {
    Replay r;
    REQUIRE(r.control.start());
    r.advance(2.7f);
    REQUIRE(r.input.gamepad_axis(0, GamepadAxis::LeftX) == 1.0f);
    r.advance(0.05f, false, false);
    REQUIRE(r.input.gamepad_axis(0, GamepadAxis::LeftX) == 0.0f);
}

TEST_CASE("A real gamepad has priority", "[body]") {
    Replay r;
    REQUIRE(r.control.start());
    r.advance(2.7f);
    r.input.handle(GamepadConnectedEvent{0});  // the platform does this when it is plugged in
    r.input.handle(GamepadAxisEvent{0, GamepadAxis::LeftX, -0.5f});
    r.advance(0.1f, true);
    REQUIRE(r.input.gamepad_axis(0, GamepadAxis::LeftX) == -0.5f);
    r.input.handle(GamepadDisconnectedEvent{0});
    r.advance(0.05f);
    REQUIRE(r.input.gamepad_axis(0, GamepadAxis::LeftX) == 1.0f);
}

TEST_CASE("Automated runs do not open the camera", "[body]") {
    BodyControl control;
    BodyControl::Desc desc;
    desc.camera = false;
    control.configure(desc);
    REQUIRE_FALSE(control.start());
    REQUIRE_FALSE(control.active());
}

TEST_CASE("Lua turns body control on and sees the player as in a mirror", "[body][scripting]") {
    Replay r;
    Scene scene;
    ScriptHost host;
    ScriptContext ctx;
    ctx.input = &r.input;
    ctx.body = &r.control;
    REQUIRE(host.init(scene, std::move(ctx)));
    const auto run = [&](std::string_view code) {
        std::string error;
        const bool ok = host.run_string(code, "=test", &error);
        INFO(error);
        REQUIRE(ok);
    };
    run("assert(input.body() == nil and input.set_body_control(true))");
    r.advance(0.5f);
    run("assert(input.body().state == 'calibrating')");
    r.advance(2.2f);
    run(R"(
        local b = input.body()
        assert(b.state == "ready" and b.move == 1 and b.run and not b.jump and b.lean > 18)
        assert(b.points.right_shoulder.x > b.points.left_shoulder.x and b.points.neck.y < b.points.left_hip.y)
        assert(b.points.left_knee == nil)
        assert(input.set_body_control(false) and input.body() == nil)
    )");
}

TEST_CASE("Lua sets the player's own poses, and they stay when it starts again", "[body][scripting]") {
    Replay r;  // leans at 2 s, raises the right hand at 3.3 s
    Scene scene;
    ScriptHost host;
    ScriptContext ctx;
    ctx.input = &r.input;
    ctx.body = &r.control;
    REQUIRE(host.init(scene, std::move(ctx)));
    std::string error;
    const auto run = [&](std::string_view code) {
        const bool ok = host.run_string(code, "=test", &error);
        INFO(error);
        REQUIRE(ok);
    };
    run("assert(input.set_body_control(true))");
    r.advance(1.9f);
    run("local s = input.body().standing; assert(s.neck and not s.left_knee)");
    r.advance(1.6f);
    run(R"(
        local raised, standing = input.body().points, input.body().standing
        assert(input.body_difference(standing, standing) == 0 and input.body_difference(standing, raised) > 1)
        input.set_body_actions{ walk_left = raised }
        input.set_body_control(false)
        assert(input.set_body_control(true))
    )");
    r.advance(3.6f);
    REQUIRE(r.input.gamepad_axis(0, GamepadAxis::LeftX) == -1.0f);

    for (const char* bad : {"input.set_body_actions(3)", "input.set_body_actions{ fly = {} }",
                            "input.set_body_actions{ jump = 1 }", "input.set_body_actions{ jump = {} }",
                            "input.set_body_actions{ jump = { neck = { x = 1 } } }"}) {
        INFO(bad);
        REQUIRE_FALSE(host.run_string(bad, "=test", &error));
    }
    run("input.set_body_actions(nil)");
}
