// Input state for this frame (engine Input; physical US-layout key positions).
//   input.key_down(name)      held          input.key_pressed(name)   went down this frame
//   input.key_released(name)  went up this frame
//   input.mouse_down(button), input.mouse_pressed(button), input.mouse_released(button)
//       buttons: "left", "middle", "right", "x1", "x2"
//   input.mouse_position() -> x, y (window points)   input.mouse_delta() -> dx, dy
//   input.mouse_wheel() -> x, y (this frame)
//   input.set_mouse_captured(on) -> bool   hide the cursor and keep it in the window, with
//       relative motion in mouse_delta() (mouse look); input.mouse_captured() -> bool
//   input.gamepad_connected([slot])
//   input.gamepad_down(button, [slot]), input.gamepad_pressed(...), input.gamepad_released(...)
//       buttons: "south" (A / Cross), "east", "west", "north", "back", "guide", "start",
//       "left_stick", "right_stick", "left_shoulder", "right_shoulder", "dpad_up", ...
//   input.gamepad_axis(axis, [slot]) -> [-1, 1] sticks, [0, 1] triggers
//       axes: "left_x", "left_y", "right_x", "right_y", "left_trigger", "right_trigger"
//   input.set_body_control(on) -> bool   the player's gestures in front of the camera act as gamepad 0
//   input.body() -> nil while off, or { state, move, run, jump, use, again, lean, aspect, points, standing }
//   input.set_body_actions(poses | nil)   the player's own poses, { walk_left = points, ... }
//   input.body_difference(points, points) -> number   below 1 = the same pose
//   input.set_voice_control(on) -> bool   the player's recorded words act as gamepad 0; turns body control off
//   input.voice() -> nil while off, or { state, level, speaking, move, run, jump, use, again, heard, word }
//   input.set_voice_actions(words | nil)   the recordings, { jump = { word, word, word }, ... }
//   input.voice_difference(word, word) -> number   below 1 = probably the same word
//   input.release_voice()   stop walking
// Names are case-insensitive and ignore '_' and spaces ("LeftShift" = "left_shift").
// Key names: "a".."z", "0".."9", "f1".."f12", "space", "enter", "escape", "tab",
// "backspace", "left", "right", "up", "down", "left_shift", "left_ctrl", "left_alt", ...
// (the names of platform/InputTypes.cpp). An unknown name is a Lua error.

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <string>
#include <unordered_map>

#include "platform/BodyControl.h"
#include "platform/Input.h"
#include "platform/VoiceControl.h"
#include "ui/UiContext.h"
#include "scripting/bindings/Bindings.h"

namespace engine::bindings {
namespace {

std::string normalize(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for (char c : name) {
        if (c == '_' || c == ' ' || c == '-') continue;
        out += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    }
    return out;
}

template <typename Enum, std::size_t Count>
std::unordered_map<std::string, Enum> make_names(std::size_t first = 0) {
    std::unordered_map<std::string, Enum> names;
    for (std::size_t i = first; i < Count; ++i) names.emplace(normalize(to_string(static_cast<Enum>(i))), static_cast<Enum>(i));
    return names;
}

struct Names {
    std::unordered_map<std::string, Key> keys = make_names<Key, kKeyCount>(1);  // skip Unknown
    std::unordered_map<std::string, MouseButton> mouse = make_names<MouseButton, kMouseButtonCount>();
    std::unordered_map<std::string, GamepadButton> buttons = make_names<GamepadButton, kGamepadButtonCount>();
    std::unordered_map<std::string, GamepadAxis> axes = make_names<GamepadAxis, kGamepadAxisCount>();
};

const Names& names() {
    static const Names n = [] {
        Names m;
        // Friendlier aliases.
        m.keys.emplace("return", Key::Enter);
        m.keys.emplace("esc", Key::Escape);
        m.keys.emplace("shift", Key::LeftShift);
        m.keys.emplace("ctrl", Key::LeftCtrl);
        m.keys.emplace("alt", Key::LeftAlt);
        m.buttons.emplace("a", GamepadButton::South);
        m.buttons.emplace("b", GamepadButton::East);
        m.buttons.emplace("x", GamepadButton::West);
        m.buttons.emplace("y", GamepadButton::North);
        return m;
    }();
    return n;
}

template <typename Map>
auto lookup(const Map& map, std::string_view name, const char* kind) {
    // The common case (an exact lower-case name) does not allocate.
    if (const auto it = map.find(std::string(name)); it != map.end()) return it->second;
    if (const auto it = map.find(normalize(name)); it != map.end()) return it->second;
    throw sol::error(std::format("unknown {} name \"{}\" (see engine/scripting/README.md for the names)", kind, name));
}

std::uint32_t slot_of(sol::optional<int> slot) {
    const int s = slot.value_or(0);
    if (s < 0 || s >= static_cast<int>(kMaxGamepads)) {
        throw sol::error(std::format("gamepad slot {} is out of range [0, {}]", s, kMaxGamepads - 1));
    }
    return static_cast<std::uint32_t>(s);
}

const char* name_of(BodyState s) {
    switch (s) {
        case BodyState::Starting: return "starting";
        case BodyState::Denied: return "denied";
        case BodyState::Failed: return "failed";
        case BodyState::Searching: return "searching";
        case BodyState::Calibrating: return "calibrating";
        case BodyState::Ready: return "ready";
    }
    return "failed";
}

// In the order of BodyJoint.
constexpr std::array<const char*, kBodyJointCount> kJointNames{
    "nose",       "neck",        "left_shoulder", "right_shoulder", "left_elbow", "right_elbow", "left_wrist",
    "right_wrist", "left_hip",   "right_hip",     "left_knee",      "right_knee", "left_ankle",  "right_ankle"};
constexpr float kShownConfidence = 0.3f;

// In the order of BodyAction.
constexpr std::array<const char*, kBodyActionCount> kActionNames{"walk_left", "walk_right", "run_left", "run_right",
                                                                 "jump",      "use",        "again"};

// As in a mirror: the player's right is on the right.
sol::table points_table(sol::state_view lua, const BodyPose& pose) {
    sol::table points = lua.create_table();
    for (std::size_t i = 0; i < kBodyJointCount; ++i) {
        const BodyPoint& p = pose.joints[i];
        if (p.confidence < kShownConfidence) continue;
        points[kJointNames[i]] = lua.create_table_with("x", pose.aspect - p.x, "y", p.y);
    }
    return points;
}

BodyPose pose_from(const sol::object& value, const std::string& what) {
    if (value.get_type() != sol::type::table) {
        throw sol::error(std::format("{}: expected the points of a pose, as in input.body().points", what));
    }
    const sol::table points = value.as<sol::table>();
    BodyPose pose;
    for (std::size_t i = 0; i < kBodyJointCount; ++i) {
        const sol::object point = points[kJointNames[i]];
        if (point.get_type() == sol::type::lua_nil) continue;
        sol::optional<float> x, y;
        if (point.get_type() == sol::type::table) {
            const sol::table t = point.as<sol::table>();
            x = t.get<sol::optional<float>>("x");
            y = t.get<sol::optional<float>>("y");
        }
        if (!x || !y || !std::isfinite(*x) || !std::isfinite(*y)) {
            throw sol::error(std::format("{}: {} must be {{ x = number, y = number }}", what, kJointNames[i]));
        }
        pose.joints[i] = {pose.aspect - *x, *y, 1.0f};
    }
    for (const BodyJoint j : {BodyJoint::Neck, BodyJoint::LeftHip, BodyJoint::RightHip}) {
        if (pose[j].confidence == 0.0f) {
            throw sol::error(std::format("{}: a pose needs {}", what, kJointNames[static_cast<std::size_t>(j)]));
        }
    }
    return pose;
}

const char* name_of(VoiceState s) {
    switch (s) {
        case VoiceState::Starting: return "starting";
        case VoiceState::Denied: return "denied";
        case VoiceState::Failed: return "failed";
        case VoiceState::Calibrating: return "calibrating";
        case VoiceState::Ready: return "ready";
    }
    return "failed";
}

// In the order of VoiceAction.
constexpr std::array<const char*, kVoiceActionCount> kVoiceNames{"walk_left", "walk_right", "run",  "stop",
                                                                 "jump",      "use",        "again"};
constexpr std::size_t kMaxTakes = 8;
constexpr float kMaxFeature = 1000.0f;  // far beyond any real word

// A word is one flat array of numbers, kVoiceFeatures for each frame.
sol::table word_table(sol::state_view lua, const VoiceWord& word) {
    sol::table t = lua.create_table(static_cast<int>(word.frames.size() * kVoiceFeatures), 0);
    int i = 0;
    for (const VoiceFrame& f : word.frames) {
        // Three decimals are plenty and keep a save small.
        for (const float v : f) t[++i] = std::round(static_cast<double>(v) * 1000.0) / 1000.0;
    }
    return t;
}

VoiceWord word_from(const sol::object& value, const std::string& what) {
    const std::string expected = std::format("{}: expected a word, as in input.voice().word", what);
    if (value.get_type() != sol::type::table) throw sol::error(expected);
    const sol::table t = value.as<sol::table>();
    const std::size_t n = t.size();
    if (n % kVoiceFeatures != 0 || n < kVoiceMinFrames * kVoiceFeatures || n > kVoiceMaxFrames * kVoiceFeatures) {
        throw sol::error(expected);
    }
    VoiceWord word;
    word.frames.resize(n / kVoiceFeatures);
    for (std::size_t i = 0; i < n; ++i) {
        const auto v = t.get<sol::optional<double>>(i + 1);
        if (!v || !(std::abs(*v) <= kMaxFeature)) throw sol::error(expected);
        word.frames[i / kVoiceFeatures][i % kVoiceFeatures] = static_cast<float>(*v);
    }
    return word;
}

VoiceActions voice_actions_from(const sol::object& words) {
    VoiceActions actions;
    if (!words.valid() || words.get_type() == sol::type::lua_nil) return actions;
    if (words.get_type() != sol::type::table) {
        throw sol::error("input.set_voice_actions: expected a table of recordings, or nil");
    }
    for (const auto& [key, value] : words.as<sol::table>()) {
        const std::string name = key.get_type() == sol::type::string ? key.as<std::string>() : "?";
        const auto it = std::find(kVoiceNames.begin(), kVoiceNames.end(), name);
        if (it == kVoiceNames.end()) {
            throw sol::error(std::format("input.set_voice_actions: unknown action \"{}\" (walk_left, walk_right, run, "
                                         "stop, jump, use, again)", name));
        }
        const std::string what = "input.set_voice_actions: " + name;
        if (value.get_type() != sol::type::table) throw sol::error(what + ": expected a list of words");
        const sol::table takes = value.as<sol::table>();
        const std::size_t count = takes.size();
        if (count == 0 || count > kMaxTakes) {
            throw sol::error(std::format("{}: expected a list of 1 to {} words", what, kMaxTakes));
        }
        for (std::size_t i = 1; i <= count; ++i) {
            actions[static_cast<std::size_t>(it - kVoiceNames.begin())].push_back(
                word_from(takes[i], std::format("{}[{}]", what, i)));
        }
    }
    return actions;
}

}  // namespace

void bind_input(ScriptHost::Impl& host) {
    sol::table input = host.lua.create_named_table("input");
    const Input* in = host.context.input;
    const Names& n = names();

    input["key_down"] = [in, &n](std::string_view k) { return in && in->key_down(lookup(n.keys, k, "key")); };
    input["key_pressed"] = [in, &n](std::string_view k) { return in && in->key_pressed(lookup(n.keys, k, "key")); };
    input["key_released"] = [in, &n](std::string_view k) { return in && in->key_released(lookup(n.keys, k, "key")); };

    input["mouse_down"] = [in, &n](std::string_view b) {
        return in && in->mouse_down(lookup(n.mouse, b, "mouse button"));
    };
    input["mouse_pressed"] = [in, &n](std::string_view b) {
        return in && in->mouse_pressed(lookup(n.mouse, b, "mouse button"));
    };
    input["mouse_released"] = [in, &n](std::string_view b) {
        return in && in->mouse_released(lookup(n.mouse, b, "mouse button"));
    };
    input["mouse_position"] = [in] {
        const Vec2f p = in ? in->mouse_position() : Vec2f{};
        return std::make_tuple(p.x, p.y);
    };
    // The game view's size in the same points as mouse_position (the window, or the editor's
    // game view), so a script can turn the cursor into a camera ray at any window size.
    input["view_size"] = [&host] {
        const ui::UiContext* ctx = host.context.ui;
        if (ctx == nullptr) return std::make_tuple(static_cast<double>(ui::kReferenceWidth), static_cast<double>(ui::kReferenceHeight));
        return std::make_tuple(static_cast<double>(ctx->width_units() * ctx->scale()),
                               static_cast<double>(ctx->height_units() * ctx->scale()));
    };
    input["mouse_delta"] = [in] {
        const Vec2f p = in ? in->mouse_delta() : Vec2f{};
        return std::make_tuple(p.x, p.y);
    };
    input["mouse_wheel"] = [in] {
        const Vec2f p = in ? in->mouse_wheel() : Vec2f{};
        return std::make_tuple(p.x, p.y);
    };

    input["set_mouse_captured"] = [&host](bool on) {
        if (!host.context.set_mouse_captured) return false;
        const bool ok = host.context.set_mouse_captured(on);
        if (ok) host.mouse_captured = on;
        return ok;
    };
    input["mouse_captured"] = [&host] { return host.mouse_captured; };

    input["gamepad_connected"] = [in](sol::optional<int> slot) { return in && in->gamepad_connected(slot_of(slot)); };
    input["gamepad_down"] = [in, &n](std::string_view b, sol::optional<int> slot) {
        return in && in->gamepad_down(slot_of(slot), lookup(n.buttons, b, "gamepad button"));
    };
    input["gamepad_pressed"] = [in, &n](std::string_view b, sol::optional<int> slot) {
        return in && in->gamepad_pressed(slot_of(slot), lookup(n.buttons, b, "gamepad button"));
    };
    input["gamepad_released"] = [in, &n](std::string_view b, sol::optional<int> slot) {
        return in && in->gamepad_released(slot_of(slot), lookup(n.buttons, b, "gamepad button"));
    };
    input["gamepad_axis"] = [in, &n](std::string_view a, sol::optional<int> slot) {
        return in ? in->gamepad_axis(slot_of(slot), lookup(n.axes, a, "gamepad axis")) : 0.0f;
    };

    BodyControl* body = host.context.body;
    VoiceControl* voice = host.context.voice;
    input["set_body_control"] = [body, voice](bool on) {
        if (body == nullptr) return false;
        if (!on) {
            body->stop();
            return true;
        }
        if (!body->start()) return false;
        if (voice != nullptr) voice->stop();  // both play as gamepad 0
        return true;
    };
    input["body"] = [body](sol::this_state state) -> sol::object {
        if (body == nullptr || !body->active()) return sol::make_object(state, sol::lua_nil);
        sol::state_view lua(state);
        const BodySignals& s = body->signals();
        sol::table t = lua.create_table(0, 10);
        t["state"] = name_of(body->state());
        t["move"] = s.move;
        t["run"] = s.run;
        t["jump"] = s.jump;
        t["use"] = s.use;
        t["again"] = s.again;
        t["lean"] = s.lean;
        const BodyPose* pose = body->pose();
        if (pose != nullptr) t["aspect"] = pose->aspect;
        t["points"] = pose != nullptr ? points_table(lua, *pose) : lua.create_table();
        if (const BodyPose* standing = body->standing()) t["standing"] = points_table(lua, *standing);
        return t;
    };
    input["set_body_actions"] = [body](sol::object poses) {
        BodyActions actions;
        if (poses.get_type() == sol::type::table) {
            for (const auto& [key, value] : poses.as<sol::table>()) {
                const std::string name = key.get_type() == sol::type::string ? key.as<std::string>() : "?";
                const auto it = std::find(kActionNames.begin(), kActionNames.end(), name);
                if (it == kActionNames.end()) {
                    throw sol::error(std::format("input.set_body_actions: unknown action \"{}\" (walk_left, walk_right, "
                                                 "run_left, run_right, jump, use, again)", name));
                }
                actions[static_cast<std::size_t>(it - kActionNames.begin())] =
                    pose_from(value, "input.set_body_actions: " + name);
            }
        } else if (poses.valid() && poses.get_type() != sol::type::lua_nil) {
            throw sol::error("input.set_body_actions: expected a table of poses, or nil");
        }
        if (body != nullptr) body->set_actions(actions);
    };
    input["body_difference"] = [](sol::object a, sol::object b) {
        return body_difference(pose_from(a, "input.body_difference"), pose_from(b, "input.body_difference"));
    };

    input["set_voice_control"] = [body, voice](bool on) {
        if (voice == nullptr) return false;
        if (!on) {
            voice->stop();
            return true;
        }
        if (!voice->start()) return false;
        if (body != nullptr) body->stop();
        return true;
    };
    input["voice"] = [voice](sol::this_state state) -> sol::object {
        if (voice == nullptr || !voice->active()) return sol::make_object(state, sol::lua_nil);
        sol::state_view lua(state);
        const BodySignals& s = voice->signals();
        sol::table t = lua.create_table(0, 10);
        t["state"] = name_of(voice->state());
        t["level"] = voice->level();
        t["speaking"] = voice->speaking();
        t["move"] = s.move;
        t["run"] = s.run;
        t["jump"] = s.jump;
        t["use"] = s.use;
        t["again"] = s.again;
        if (voice->heard() != VoiceAction::Count) t["heard"] = kVoiceNames[static_cast<std::size_t>(voice->heard())];
        if (const VoiceWord* word = voice->word()) t["word"] = word_table(lua, *word);
        return t;
    };
    input["set_voice_actions"] = [voice](sol::object words) {
        VoiceActions actions = voice_actions_from(words);
        if (voice != nullptr) voice->set_actions(std::move(actions));
    };
    input["voice_difference"] = [](sol::object a, sol::object b) {
        return voice_difference(word_from(a, "input.voice_difference"), word_from(b, "input.voice_difference"));
    };
    input["release_voice"] = [voice] {
        if (voice != nullptr) voice->release();
    };
}

}  // namespace engine::bindings
