#include "platform/BodyGestures.h"

#include <algorithm>
#include <cmath>

namespace engine {
namespace {

constexpr float kDegrees = 57.29578f;
constexpr float kStillLean = 3.0f;       // calibration: degrees and torso lengths that count as still
constexpr float kStillMove = 0.06f;
constexpr float kStraight = 15.0f;       // calibration: more lean than this is not standing straight
constexpr float kCrouched = 0.12f;       // torso lengths below standing
constexpr float kLongCrouch = 5.0f;      // seconds after which "crouched" is just where the player is now
constexpr float kLanded = 0.06f;         // torso lengths above standing
constexpr float kLongestJump = 1.2f;     // seconds; longer means the player moved nearer
constexpr float kFollow = 0.35f;         // image heights a followed person can move between two poses
constexpr float kSeen = 0.2f;            // confidence to consider a person at all

float seconds(std::int64_t ns) { return static_cast<float>(static_cast<double>(ns) * 1e-9); }
float ease(float dt, float time) { return 1.0f - std::exp(-dt / std::max(time, 1e-4f)); }

}  // namespace

bool BodyGestures::measure(const BodyPose& pose, Body& out) const {
    const BodyPoint& neck = pose[BodyJoint::Neck];
    const BodyPoint& lh = pose[BodyJoint::LeftHip];
    const BodyPoint& rh = pose[BodyJoint::RightHip];
    if (std::min({neck.confidence, lh.confidence, rh.confidence}) < config_.min_confidence) return false;
    const float hip_x = (lh.x + rh.x) * 0.5f, hip_y = (lh.y + rh.y) * 0.5f;
    const float right = hip_x - neck.x, up = hip_y - neck.y;  // the player's right is the image's left
    out.torso = std::hypot(right, up);
    if (out.torso < 0.05f || up <= 0.0f) return false;
    out.neck_x = neck.x;
    out.neck_y = neck.y;
    out.height = (neck.y + hip_y) * 0.5f;
    out.lean = std::atan2(right, up) * kDegrees;
    return true;
}

void BodyGestures::update(const BodyPose* pose, std::int64_t now_ns) {
    Body body{};
    if (pose != nullptr && measure(*pose, body)) {
        const std::int64_t t = pose->captured_ns;
        const bool back = !seen_ || seconds(t - seen_ns_) > config_.lost_after;
        const float dt = back ? 0.0f : std::max(0.0f, seconds(t - seen_ns_));
        if (!seen_ || seconds(t - seen_ns_) > config_.forget_after) {
            calibrated_ = false;
            samples_ = 0;
        }
        seen_ = true;
        seen_ns_ = t;
        if (!calibrated_) {
            state_ = BodyState::Calibrating;
            calibrate(*pose, body, t);
        } else {
            state_ = BodyState::Ready;
            const bool left = hand_up(*pose, body, BodyJoint::LeftWrist, BodyJoint::LeftElbow);
            const bool right = hand_up(*pose, body, BodyJoint::RightWrist, BodyJoint::RightElbow);
            if (back) last_height_ = body.height;
            read_jump(body, dt, t);
            read_lean(body, dt, left || right);
            if (!jumping_) read_actions(*pose, t);  // in the air the arms fly anywhere
            if (held_ == BodyAction::Count) {
                read_hands(left, right, t);
            } else {
                one_up_ = both_up_ = false;
                hand_used_ = left || right;  // these hands belong to the pose
            }
            combine(t);
        }
    } else if (!seen_ || seconds(now_ns - seen_ns_) > config_.lost_after) {
        state_ = BodyState::Searching;
        signals_ = {};
        release();
        hand_used_ = true;  // a hand that is still up when the player comes back does nothing
        if (!calibrated_) samples_ = 0;
        return;
    }
    // The buttons' times run on every frame, not only on those with a pose.
    if (signals_.jump && seconds(now_ns - jump_ns_) >= config_.jump_hold) signals_.jump = false;
    if (signals_.use && seconds(now_ns - use_ns_) >= config_.pulse) signals_.use = false;
    if (signals_.again && seconds(now_ns - again_ns_) >= config_.pulse) signals_.again = false;
}

void BodyGestures::release() {
    jumping_ = false;
    one_up_ = both_up_ = false;
    lean_move_ = last_move_ = 0;
    lean_run_ = last_run_ = false;
    held_ = candidate_ = BodyAction::Count;
    carry_until_ns_ = 0;
}

void BodyGestures::set_actions(const BodyActions& actions) {
    actions_ = actions;
    held_ = candidate_ = BodyAction::Count;
}

void BodyGestures::calibrate(const BodyPose& pose, const Body& body, std::int64_t t) {
    const bool still = samples_ > 0 && std::fabs(body.lean - first_.lean) < kStillLean &&
                       std::fabs(body.height - first_.height) < kStillMove * first_.torso &&
                       std::fabs(body.neck_x - first_.neck_x) < kStillMove * first_.torso;
    if (!still || std::fabs(body.lean) > kStraight) {
        first_ = body;
        samples_ = 0;
        still_since_ns_ = t;
        sum_lean_ = sum_height_ = sum_torso_ = 0.0f;
        sum_joints_ = {};
    }
    ++samples_;
    sum_lean_ += body.lean;
    sum_height_ += body.height;
    sum_torso_ += body.torso;
    for (std::size_t i = 0; i < kBodyJointCount; ++i) {
        const BodyPoint& p = pose.joints[i];
        if (p.confidence < config_.min_confidence) continue;
        sum_joints_[i].x += p.x;
        sum_joints_[i].y += p.y;
        sum_joints_[i].confidence += 1.0f;
    }
    if (seconds(t - still_since_ns_) < config_.calibration) return;
    const float n = static_cast<float>(samples_);
    neutral_lean_ = sum_lean_ / n;
    standing_ = sum_height_ / n;
    torso_ = sum_torso_ / n;
    last_height_ = body.height;
    neutral_pose_ = pose;
    for (std::size_t i = 0; i < kBodyJointCount; ++i) {
        const BodyPoint& sum = sum_joints_[i];
        const bool seen = sum.confidence > 0.5f * n;
        neutral_pose_.joints[i] = seen ? BodyPoint{sum.x / sum.confidence, sum.y / sum.confidence, 1.0f} : BodyPoint{};
    }
    low_for_ = 0.0f;
    signals_ = {};
    release();
    landed_ = false;
    hand_used_ = true;
    calibrated_ = true;
    state_ = BodyState::Ready;
}

void BodyGestures::read_jump(const Body& body, float dt, std::int64_t t) {
    const float rise = (standing_ - body.height) / torso_;
    const float speed = dt > 0.0f ? (last_height_ - body.height) / (torso_ * dt) : 0.0f;
    last_height_ = body.height;
    if (jumping_) {
        const float air = seconds(t - jump_ns_);
        if (rise < kLanded || air > kLongestJump) {
            if (rise >= kLanded) standing_ = body.height;
            jumping_ = false;
            landed_ = true;
            landed_ns_ = t;
        }
        return;
    }
    if (rise > config_.jump_rise && speed > config_.jump_speed) {
        jumping_ = true;
        jump_ns_ = t;
        signals_.jump = true;
        return;
    }
    // Follow a player who steps nearer or further, but not one who crouches to take off.
    low_for_ = rise < -kCrouched ? low_for_ + dt : 0.0f;
    if (low_for_ > 0.0f && low_for_ < kLongCrouch) return;
    standing_ += (body.height - standing_) * ease(dt, 1.0f);
    torso_ += (body.torso - torso_) * ease(dt, 3.0f);
}

void BodyGestures::read_lean(const Body& body, float dt, bool hand_up) {
    signals_.lean += (body.lean - neutral_lean_ - signals_.lean) * ease(dt, config_.lean_smoothing);
    const float amount = std::fabs(signals_.lean);
    const int side = signals_.lean > 0.0f ? 1 : -1;
    // Jumping straightens the body: she keeps going, unless the player clearly leans back.
    if (jumping_ && lean_move_ != 0 && !(side != lean_move_ && amount > config_.walk_on)) return;
    if (lean_move_ != 0 && (side != lean_move_ || amount < config_.walk_off)) lean_move_ = 0;
    // Raising an arm tilts the body a little: that alone does not start a walk.
    if (lean_move_ == 0 && amount > config_.walk_on && !hand_up) lean_move_ = side;
    if (lean_move_ == 0) lean_run_ = false;
    else lean_run_ = amount > (lean_run_ ? config_.run_off : config_.run_on);
}

bool BodyGestures::hand_up(const BodyPose& pose, const Body& body, BodyJoint wrist, BodyJoint elbow) const {
    const BodyPoint& nose = pose[BodyJoint::Nose];
    const float head = nose.confidence >= config_.min_confidence ? nose.y : body.neck_y - 0.35f * torso_;
    if (pose[wrist].confidence >= config_.min_confidence) return pose[wrist].y < head - config_.hand_height * torso_;
    // The hand is above the picture: a raised elbow tells.
    return pose[elbow].confidence >= config_.min_confidence && pose[elbow].y < body.neck_y - 0.2f * torso_;
}

void BodyGestures::read_hands(bool left, bool right, std::int64_t t) {
    const bool both = left && right, one = left != right;
    if (!left && !right) hand_used_ = false;
    if (jumping_ || (landed_ && seconds(t - landed_ns_) < config_.after_jump)) {
        if (left || right) hand_used_ = true;
        one_up_ = both_up_ = false;
        return;
    }
    if (one && !one_up_) one_since_ns_ = t;
    if (both && !both_up_) both_since_ns_ = t;
    one_up_ = one;
    both_up_ = both;
    if (hand_used_) return;
    if (one && !recorded(BodyAction::Use) && seconds(t - one_since_ns_) >= config_.use_after) {
        signals_.use = true;
        use_ns_ = t;
        hand_used_ = true;
    } else if (both && !recorded(BodyAction::Again) && seconds(t - both_since_ns_) >= config_.again_after) {
        signals_.again = true;
        again_ns_ = t;
        hand_used_ = true;
    }
}

// Which recorded pose the player is in, and the buttons of those that press one.
void BodyGestures::read_actions(const BodyPose& pose, std::int64_t t) {
    const float neutral = body_difference(pose, neutral_pose_, config_.min_confidence);
    BodyAction best = BodyAction::Count;
    float least = 0.0f;
    for (std::size_t i = 0; i < kBodyActionCount; ++i) {
        if (!actions_[i]) continue;
        const bool held = held_ == static_cast<BodyAction>(i);
        const float d = body_difference(pose, *actions_[i], config_.min_confidence);
        if (d > (held ? config_.pose_keep : config_.pose_near)) continue;
        if (d > neutral * (held ? config_.pose_neutral_keep : config_.pose_neutral)) continue;
        const float score = held ? d * 0.8f : d;  // between two poses the current one stays
        if (best == BodyAction::Count || score < least) best = static_cast<BodyAction>(i), least = score;
    }
    if (best != candidate_) candidate_ = best, candidate_ns_ = t;
    if (candidate_ != held_ && seconds(t - candidate_ns_) >= config_.pose_after) {
        held_ = candidate_;
        held_ns_ = t;
        held_used_ = landed_ && seconds(t - landed_ns_) < config_.after_jump;
    }
    if (held_used_) return;
    if (held_ == BodyAction::Jump) {
        signals_.jump = true;
        jump_ns_ = t;
        held_used_ = true;
        if (last_move_ != 0 && seconds(t - last_move_ns_) < config_.carry_move) {
            carry_until_ns_ = t + static_cast<std::int64_t>(config_.jump_hold * 1e9f);
        }
    } else if (held_ == BodyAction::Use) {
        signals_.use = true;
        use_ns_ = t;
        held_used_ = true;
    } else if (held_ == BodyAction::Again && seconds(t - held_ns_) >= config_.again_after) {
        signals_.again = true;
        again_ns_ = t;
        held_used_ = true;
    }
}

// Where to walk: the recorded pose decides, else leaning, for the actions without a pose.
void BodyGestures::combine(std::int64_t t) {
    int move = 0;
    bool run = false;
    if (held_ == BodyAction::WalkLeft || held_ == BodyAction::RunLeft) {
        move = -1;
        run = held_ == BodyAction::RunLeft;
    } else if (held_ == BodyAction::WalkRight || held_ == BodyAction::RunRight) {
        move = 1;
        run = held_ == BodyAction::RunRight;
    } else if (held_ == BodyAction::Count && lean_move_ != 0) {
        const bool left = lean_move_ < 0;
        run = lean_run_ && !recorded(left ? BodyAction::RunLeft : BodyAction::RunRight);
        if (run || !recorded(left ? BodyAction::WalkLeft : BodyAction::WalkRight)) move = lean_move_;
    }
    if (move == 0 && jumping_) {  // she keeps going in the air
        move = signals_.move;
        run = signals_.run;
    } else if (move == 0 && t < carry_until_ns_) {
        move = last_move_;
        run = last_run_;
    } else if (move != 0) {
        last_move_ = move;
        last_run_ = run;
        last_move_ns_ = t;
    }
    signals_.move = move;
    signals_.run = run;
}

std::size_t select_body(std::span<const BodyPose> people, const BodyPose* previous) {
    std::size_t best = people.size(), nearest = people.size();
    float longest = 0.0f, distance = kFollow;
    for (std::size_t i = 0; i < people.size(); ++i) {
        const BodyPoint& neck = people[i][BodyJoint::Neck];
        const BodyPoint& lh = people[i][BodyJoint::LeftHip];
        const BodyPoint& rh = people[i][BodyJoint::RightHip];
        const BodyPoint& hip = lh.confidence > rh.confidence ? lh : rh;
        if (neck.confidence < kSeen) continue;
        // Too near to show the hips: the torso is about 2.5 times the neck to a shoulder.
        const BodyPoint& ls = people[i][BodyJoint::LeftShoulder];
        const BodyPoint& rs = people[i][BodyJoint::RightShoulder];
        const BodyPoint& shoulder = ls.confidence > rs.confidence ? ls : rs;
        float torso = 0.01f;
        if (hip.confidence >= kSeen) torso = std::hypot(neck.x - hip.x, neck.y - hip.y);
        else if (shoulder.confidence >= kSeen) torso = 2.5f * std::hypot(neck.x - shoulder.x, neck.y - shoulder.y);
        if (torso > longest) longest = torso, best = i;
        if (previous == nullptr) continue;
        const BodyPoint& before = (*previous)[BodyJoint::Neck];
        const float d = std::hypot(neck.x - before.x, neck.y - before.y);
        if (d < distance) distance = d, nearest = i;
    }
    return nearest < people.size() ? nearest : best;
}

}  // namespace engine
