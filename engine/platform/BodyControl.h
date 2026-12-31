#pragma once

#include <cstdint>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "platform/BodyCamera.h"
#include "platform/BodyGestures.h"
#include "platform/GestureGamepad.h"

namespace engine {

class Input;

// Playing with the body in front of the camera, turned on by the game (Lua input.set_body_control)
// or from the start with --body-control. The player's gestures (BodyGestures.h) reach the game as a gamepad in slot 0, so games need no code for it:
//   lean = left stick X, lean more = left trigger too, jump = south, one hand up = west,
//   both hands up = start.
// A real gamepad in slot 0 has priority. Lua sees the player with input.body().
//
// Development: ENGINE_BODY_RECORD=file writes the joints of every pose (numbers, never images);
// ENGINE_BODY_REPLAY=file plays such a file instead of the camera, in game time, also headless.
class BodyControl {
public:
    struct Desc {
        bool camera = true;       // false: only a replay (automated runs never open the camera)
        std::string record_path;  // empty = no recording
        std::string replay_path;  // not empty: replaces the camera
    };

    void configure(const Desc& desc) { desc_ = desc; }
    // Turns it on; the camera opens in the background (state() tells). False (logged) if there is
    // nothing to read poses from. Nothing happens if it is on already.
    bool start();
    // Turns it off and closes the camera; the gamepad goes away in the next update().
    void stop();
    bool active() const { return active_; }

    // The player's own poses (BodyActions.h); they stay when it is turned off and on.
    void set_actions(const BodyActions& actions) {
        actions_ = actions;
        gestures_.set_actions(actions);
    }
    const BodyPose* standing() const { return gestures_.standing(); }

    // Every frame, after the OS events. `now_ns` is Clock::now_ns(), or the game time with a replay
    // (see replaying()). `real_gamepad`: slot 0 belongs to a gamepad. Without focus everything is released.
    void update(Input& input, std::int64_t now_ns, bool real_gamepad, bool focused);

    bool replaying() const { return !desc_.replay_path.empty(); }
    BodyState state() const;
    const BodySignals& signals() const { return gestures_.signals(); }
    const BodyPose* pose() const { return state() >= BodyState::Searching && has_pose_ ? &pose_ : nullptr; }

private:
    bool next_pose(std::int64_t now_ns);
    void report(std::int64_t now_ns);

    Desc desc_;
    bool active_ = false;
    std::unique_ptr<BodyCamera> camera_;  // null while off or replaying
    std::vector<BodyPose> replay_;
    std::size_t replay_next_ = 0;
    std::int64_t start_ns_ = -1;  // the recording's or the replay's time zero
    std::ofstream record_;
    BodyGestures gestures_;
    BodyActions actions_{};
    BodyPose pose_;
    bool has_pose_ = false;
    GestureGamepad gamepad_;
    // Measurements, logged every few seconds.
    std::int64_t report_ns_ = 0;
    BodyCamera::Stats reported_;
    std::int64_t delay_sum_ns_ = 0, delay_max_ns_ = 0;
    int delays_ = 0;
};

// The recording format: one pose per line, "seconds aspect" and "x y confidence" of every joint in the
// order of BodyJoint; lines that start with '#' are comments. Times start at 0.
bool load_body_recording(const std::string& path, std::vector<BodyPose>& out);
std::string body_recording_line(const BodyPose& pose, std::int64_t start_ns);

}  // namespace engine
