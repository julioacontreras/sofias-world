#pragma once

#include <cstdint>
#include <span>

#include "platform/BodyActions.h"
#include "platform/BodyPose.h"

namespace engine {

// Turns the poses of a standing player into the signals of a platform game:
//   lean the body to a side      walk that way; lean more: run
//   jump                         jump
//   raise one hand over the head use (once per raise)
//   hold both hands up           again
//
// The player first stands straight for a moment (Calibrating), which gives the neutral lean, the
// standing height and the torso length that all distances are measured in, so it does not matter
// how near the camera is.
//
// A player can also bring poses of their own (set_actions). Each replaces the gesture of its action:
// the action happens while the player is in that pose. A real jump always jumps. No platform code and no clock: tests drive it with made-up poses.
struct BodyGestureConfig {
    float walk_on = 8.0f, walk_off = 5.0f;    // lean in degrees: starts and stops walking
    float run_on = 18.0f, run_off = 14.0f;
    float lean_smoothing = 0.05f;             // seconds
    float jump_rise = 0.12f;                  // torso lengths above standing
    float jump_speed = 0.8f;                  // torso lengths per second, upwards
    float jump_hold = 0.45f;                  // the button stays down: letting go cuts the jump short
    float after_jump = 0.4f;                  // no "use" this long after landing: arms fly up in a jump
    float hand_height = 0.15f;                // torso lengths above the nose
    float use_after = 0.12f;                  // seconds the hand is up
    float again_after = 1.0f;                 // seconds both hands are up
    float pulse = 0.1f;                       // how long "use" and "again" last
    float calibration = 1.5f;                 // seconds standing still
    float lost_after = 0.25f;                 // without a pose: everything is released
    float forget_after = 2.0f;                // without a pose: calibrate again
    float min_confidence = 0.3f;
    // Recorded poses, in body_difference() units.
    float pose_near = 1.6f, pose_keep = 2.0f;           // enters and leaves the pose
    float pose_neutral = 0.7f, pose_neutral_keep = 0.85f;  // at most this much of the way to standing
    float pose_after = 0.1f;                  // seconds in (or out of) the pose before it counts
    float carry_move = 0.5f;                  // a jump pose this soon after walking jumps that way
};

enum class BodyState : std::uint8_t {
    Starting,     // the camera is starting or waits for permission
    Denied,       // no permission to use the camera
    Failed,       // no camera, or this platform has no body control
    Searching,    // nobody is seen from head to hips
    Calibrating,  // the player should stand straight and still
    Ready,
};

struct BodySignals {
    int move = 0;  // -1 the player's left, +1 the player's right
    bool run = false;
    bool jump = false;
    bool use = false;
    bool again = false;
    float lean = 0.0f;  // degrees from neutral, + to the player's right

    bool any() const { return move != 0 || run || jump || use || again; }
};

class BodyGestures {
public:
    explicit BodyGestures(const BodyGestureConfig& config = {}) : config_(config) {}

    // Every frame. `pose` is the new pose, or null when there is none since the last call; `now_ns`
    // is on the same clock as the pose's captured_ns.
    void update(const BodyPose* pose, std::int64_t now_ns);

    // Recorded poses; an action without one keeps its gesture.
    void set_actions(const BodyActions& actions);
    // How the player stands, from the calibration; null before it.
    const BodyPose* standing() const { return calibrated_ ? &neutral_pose_ : nullptr; }

    BodyState state() const { return state_; }  // Searching, Calibrating or Ready
    const BodySignals& signals() const { return signals_; }

private:
    struct Body {
        float neck_x, neck_y;
        float height;  // y of the middle of the torso
        float torso;   // length
        float lean;    // degrees from the vertical, + to the player's right
    };
    bool measure(const BodyPose& pose, Body& out) const;
    void calibrate(const BodyPose& pose, const Body& body, std::int64_t t);
    void read_lean(const Body& body, float dt, bool hand_up);
    void read_jump(const Body& body, float dt, std::int64_t t);
    void read_hands(bool left, bool right, std::int64_t t);
    void read_actions(const BodyPose& pose, std::int64_t t);
    void combine(std::int64_t t);
    void release();
    bool recorded(BodyAction a) const { return actions_[static_cast<std::size_t>(a)].has_value(); }
    bool hand_up(const BodyPose& pose, const Body& body, BodyJoint wrist, BodyJoint elbow) const;

    BodyGestureConfig config_;
    BodyState state_ = BodyState::Searching;
    BodySignals signals_;
    bool calibrated_ = false;
    bool seen_ = false;            // a usable pose has been seen
    std::int64_t seen_ns_ = 0;     // the last one's time
    // Calibration: sums since it began.
    int samples_ = 0;
    std::int64_t still_since_ns_ = 0;
    Body first_{};
    float sum_lean_ = 0.0f, sum_height_ = 0.0f, sum_torso_ = 0.0f;
    std::array<BodyPoint, kBodyJointCount> sum_joints_{};  // confidence: how often it was seen
    // Neutral stance.
    float neutral_lean_ = 0.0f;
    float standing_ = 0.0f;        // height while standing; follows the player slowly
    float torso_ = 1.0f;
    float last_height_ = 0.0f;
    float low_for_ = 0.0f;         // seconds crouched
    bool jumping_ = false;         // from take-off to landing
    std::int64_t jump_ns_ = 0;     // take-off
    std::int64_t landed_ns_ = 0;
    bool landed_ = false;
    bool hand_used_ = false;       // this raise has done its work (or happened in a jump)
    bool one_up_ = false, both_up_ = false;
    std::int64_t one_since_ns_ = 0, both_since_ns_ = 0;
    std::int64_t use_ns_ = 0, again_ns_ = 0;
    int lean_move_ = 0;            // what leaning alone says
    bool lean_run_ = false;
    // Recorded poses.
    BodyActions actions_{};
    BodyPose neutral_pose_;
    BodyAction held_ = BodyAction::Count;       // the pose the player is in; Count = none
    BodyAction candidate_ = BodyAction::Count;  // becomes held_ after pose_after seconds
    std::int64_t candidate_ns_ = 0, held_ns_ = 0;
    bool held_used_ = false;       // this time in the pose has pressed its button
    int last_move_ = 0;            // the last walk and when, for a jump pose
    bool last_run_ = false;
    std::int64_t last_move_ns_ = 0;
    std::int64_t carry_until_ns_ = 0;
};

// Whom to follow among the people in the picture: whoever is nearest to `previous` (the pose
// followed so far, or null), else the one with the longest torso. Someone too near to show the hips
// counts too: the game can show that they are seen, although there are no gestures yet. Returns
// people.size() if nobody shows a neck.
std::size_t select_body(std::span<const BodyPose> people, const BodyPose* previous);

}  // namespace engine
