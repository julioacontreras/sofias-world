#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>

#include "BodyPoses.h"
#include "VoiceSounds.h"
#include "platform/BodyControl.h"
#include "platform/Input.h"
#include "platform/VoiceControl.h"
#include "scene/Scene.h"
#include "scripting/ScriptHost.h"

using namespace engine;
using namespace engine::test;

namespace {

const std::vector<Vowel> kLeft{kI, kE, kA}, kRight{kA, kU, kI}, kRun{kU, kE}, kStop{kA, kO, kA}, kJump{kO, kI};

void write_wav(const std::filesystem::path& path, const std::vector<float>& samples) {
    std::ofstream out(path, std::ios::binary);
    const auto put = [&](auto v) { out.write(reinterpret_cast<const char*>(&v), sizeof(v)); };
    const auto bytes = static_cast<std::uint32_t>(samples.size() * 2);
    out.write("RIFF", 4);
    put(std::uint32_t{36 + bytes});
    out.write("WAVEfmt ", 8);
    put(std::uint32_t{16});
    put(std::uint16_t{1});
    put(std::uint16_t{1});
    put(std::uint32_t{kVoiceRate});
    put(std::uint32_t{kVoiceRate * 2});
    put(std::uint16_t{2});
    put(std::uint16_t{16});
    out.write("data", 4);
    put(bytes);
    for (const float s : samples) put(static_cast<std::int16_t>(std::clamp(s, -1.0f, 1.0f) * 32767.0f));
}

// Plays what a player says, from a sound file.
struct Voice {
    std::filesystem::path path;
    VoiceControl control;
    Input input;
    std::int64_t now = 5'000'000'000;
    int jumps = 0;

    explicit Voice(const Speech& speech) {
        static int files = 0;
        path = std::filesystem::temp_directory_path() / std::format("engine_voice_test_{}_{}.wav", static_cast<const void*>(this), files++);
        write_wav(path, speech.samples);
        VoiceControl::Desc desc;
        desc.microphone = false;
        desc.replay_path = path.string();
        control.configure(desc);
        VoiceActions actions;
        const auto record = [&](VoiceAction a, const std::vector<Vowel>& w) {
            for (const float s : {0.38f, 0.42f}) actions[static_cast<std::size_t>(a)].push_back(word_of(w, s));
        };
        record(VoiceAction::WalkLeft, kLeft);
        record(VoiceAction::WalkRight, kRight);
        record(VoiceAction::Run, kRun);
        record(VoiceAction::Stop, kStop);
        record(VoiceAction::Jump, kJump);
        control.set_actions(std::move(actions));
    }
    ~Voice() { std::filesystem::remove(path); }

    void advance(float seconds, bool real = false, bool focused = true) {
        for (int i = 0; i < static_cast<int>(std::lround(seconds * 60.0f)); ++i) {
            now += 1'000'000'000 / 60;
            input.begin_frame();
            control.update(input, now, real, focused);
            jumps += input.gamepad_pressed(0, GamepadButton::South) ? 1 : 0;
        }
    }
    float move() const { return input.gamepad_axis(0, GamepadAxis::LeftX); }
    float run() const { return input.gamepad_axis(0, GamepadAxis::LeftTrigger); }
};

// Words of 0.4 s, one a second, the first at 2 s.
Speech say(std::initializer_list<std::vector<Vowel>> words) {
    Speech s;
    s.silence(2.0f);
    for (const auto& w : words) s.say(w).silence(0.6f);
    return s;
}

}  // namespace

TEST_CASE("Walking goes on until another word", "[voice]") {
    Voice v(say({kRight, kRun, kJump, kLeft, kStop, kRun}));
    v.advance(0.5f);
    REQUIRE_FALSE(v.input.gamepad_connected(0));  // off until started
    REQUIRE(v.control.start());
    v.advance(1.0f);
    REQUIRE(v.control.state() == VoiceState::Calibrating);
    v.advance(1.0f);
    REQUIRE(v.control.state() == VoiceState::Ready);
    REQUIRE((v.input.gamepad_connected(0) && v.move() == 0.0f));
    v.advance(0.9f);
    REQUIRE((v.move() == 1.0f && v.run() == 0.0f));
    REQUIRE(v.control.heard() == VoiceAction::WalkRight);
    v.advance(1.0f);
    REQUIRE((v.move() == 1.0f && v.run() == 1.0f && v.jumps == 0));
    v.advance(1.0f);  // the jump does not stop her
    REQUIRE((v.move() == 1.0f && v.run() == 1.0f && v.jumps == 1));
    v.advance(1.0f);
    REQUIRE((v.move() == -1.0f && v.run() == 0.0f));
    v.advance(1.0f);
    REQUIRE((v.move() == 0.0f && v.run() == 0.0f));
    v.advance(1.0f);  // runs the way she walked last
    REQUIRE((v.move() == -1.0f && v.run() == 1.0f && v.jumps == 1));
    v.control.release();
    v.advance(0.1f);
    REQUIRE((v.move() == 0.0f && v.run() == 0.0f));
    v.control.stop();
    v.advance(0.1f);
    REQUIRE_FALSE(v.input.gamepad_connected(0));
}

TEST_CASE("Without focus the voice does nothing", "[voice]") {
    Voice v(say({kRight, kRight}));
    REQUIRE(v.control.start());
    v.advance(2.9f);
    REQUIRE(v.move() == 1.0f);
    v.advance(1.0f, false, false);
    REQUIRE(v.move() == 0.0f);
    v.advance(0.5f);
    REQUIRE(v.move() == 0.0f);
}

TEST_CASE("A real gamepad has priority over the voice", "[voice]") {
    Voice v(say({kRight}));
    REQUIRE(v.control.start());
    v.advance(2.0f);
    v.input.handle(GamepadConnectedEvent{0});
    v.advance(1.0f, true);
    REQUIRE(v.move() == 0.0f);
    v.input.handle(GamepadDisconnectedEvent{0});
    v.advance(0.1f);
    REQUIRE(v.move() == 1.0f);
}

TEST_CASE("Automated runs do not open the microphone", "[voice]") {
    VoiceControl control;
    VoiceControl::Desc desc;
    desc.microphone = false;
    control.configure(desc);
    REQUIRE_FALSE(control.start());
    REQUIRE_FALSE(control.active());
}

TEST_CASE("Lua records words, plays with them and changes to the camera", "[voice][scripting]") {
    Voice v(say({kRight, kRight, kJump, kRight}));
    v.control.set_actions({});
    const auto poses = std::filesystem::temp_directory_path() / std::format("engine_voice_poses_{}.txt", static_cast<const void*>(&v));
    {
        std::ofstream out(poses);
        for (int i = 0; i < 90; ++i) out << body_recording_line(Player{}.pose(i * 33'333'333LL), 0) << '\n';
    }
    BodyControl body;
    BodyControl::Desc desc;
    desc.camera = false;
    desc.replay_path = poses.string();
    body.configure(desc);

    Scene scene;
    ScriptHost host;
    ScriptContext ctx;
    ctx.input = &v.input;
    ctx.body = &body;
    ctx.voice = &v.control;
    REQUIRE(host.init(scene, std::move(ctx)));
    std::string error;
    const auto run = [&](std::string_view code) {
        const bool ok = host.run_string(code, "=test", &error);
        INFO(error);
        REQUIRE(ok);
    };
    run("assert(input.voice() == nil and input.set_voice_control(true)) assert(input.voice().state == 'calibrating') input.takes = {}");
    for (int i = 0; i < 230; ++i) {
        v.advance(1.0f / 60.0f);
        run("local w = input.voice().word; if w then input.takes[#input.takes + 1] = w end");
    }
    REQUIRE(v.move() == 0.0f);  // nothing recorded yet
    run(R"(
        assert(#input.takes == 2 and input.voice_difference(input.takes[1], input.takes[1]) == 0)
        assert(input.voice_difference(input.takes[1], input.takes[2]) < 1)
        input.set_voice_actions{ walk_right = input.takes }
    )");
    v.advance(2.1f);
    REQUIRE((v.move() == 1.0f && v.jumps == 0));
    run("local s = input.voice(); assert(s.state == 'ready' and s.move == 1 and s.heard == 'walk_right' and s.level >= 0)");

    // The other control takes the gamepad over in one frame.
    run("assert(input.set_body_control(true) and input.voice() == nil)");
    for (int i = 0; i < 3; ++i) {
        v.advance(1.0f / 60.0f);
        body.update(v.input, v.now, false, true);
        REQUIRE((v.input.gamepad_connected(0) && v.move() == 0.0f));
    }
    run("assert(input.set_voice_control(true) and input.body() == nil) input.release_voice()");

    for (const char* bad : {"input.set_voice_actions(3)", "input.set_voice_actions{ fly = input.takes }",
                            "input.set_voice_actions{ jump = 1 }", "input.set_voice_actions{ jump = {} }",
                            "input.set_voice_actions{ jump = { { 1, 2, 3 } } }",
                            "local w = {} for i = 1, 130 do w[i] = 'x' end input.set_voice_actions{ jump = { w } }",
                            "local w = {} for i = 1, 130 do w[i] = 0/0 end input.set_voice_actions{ jump = { w } }",
                            "input.voice_difference(input.takes[1], nil)"}) {
        INFO(bad);
        REQUIRE_FALSE(host.run_string(bad, "=test", &error));
    }
    run("input.set_voice_actions(nil)");
    std::filesystem::remove(poses);
}
