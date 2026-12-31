#include "platform/BodyActions.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace engine {
namespace {

// How much of each difference makes another pose. The torso's is small: leaning is a few degrees.
constexpr float kTorsoDegrees = 8.0f;
constexpr float kUpperArm = 0.33f;  // torso lengths, as the rest
constexpr float kForearm = 0.38f;
constexpr float kLeg = 0.40f;

struct Limb {
    BodyJoint from, to;
    float tolerance;
};
constexpr std::array<Limb, 8> kLimbs{{
    {BodyJoint::LeftShoulder, BodyJoint::LeftElbow, kUpperArm},
    {BodyJoint::RightShoulder, BodyJoint::RightElbow, kUpperArm},
    {BodyJoint::LeftElbow, BodyJoint::LeftWrist, kForearm},
    {BodyJoint::RightElbow, BodyJoint::RightWrist, kForearm},
    {BodyJoint::LeftHip, BodyJoint::LeftKnee, kLeg},
    {BodyJoint::RightHip, BodyJoint::RightKnee, kLeg},
    {BodyJoint::LeftKnee, BodyJoint::LeftAnkle, kLeg},
    {BodyJoint::RightKnee, BodyJoint::RightAnkle, kLeg},
}};

struct Torso {
    float lean = 0.0f;  // degrees
    float length = 0.0f;
};

bool torso_of(const BodyPose& p, float min_confidence, Torso& out) {
    const BodyPoint& neck = p[BodyJoint::Neck];
    const BodyPoint& lh = p[BodyJoint::LeftHip];
    const BodyPoint& rh = p[BodyJoint::RightHip];
    if (std::min({neck.confidence, lh.confidence, rh.confidence}) < min_confidence) return false;
    const float x = (lh.x + rh.x) * 0.5f - neck.x, y = (lh.y + rh.y) * 0.5f - neck.y;
    out.length = std::hypot(x, y);
    out.lean = std::atan2(x, y) * 57.29578f;
    return out.length > 1e-3f;
}

}  // namespace

float body_difference(const BodyPose& a, const BodyPose& b, float min_confidence) {
    Torso ta, tb;
    if (!torso_of(a, min_confidence, ta) || !torso_of(b, min_confidence, tb)) return std::numeric_limits<float>::infinity();
    const float lean = std::remainder(ta.lean - tb.lean, 360.0f) / kTorsoDegrees;
    float sum = lean * lean;
    for (const Limb& limb : kLimbs) {
        const BodyPoint &a0 = a[limb.from], &a1 = a[limb.to], &b0 = b[limb.from], &b1 = b[limb.to];
        if (std::min({a0.confidence, a1.confidence, b0.confidence, b1.confidence}) < min_confidence) continue;
        const float d = std::hypot((a1.x - a0.x) / ta.length - (b1.x - b0.x) / tb.length,
                                   (a1.y - a0.y) / ta.length - (b1.y - b0.y) / tb.length) / limb.tolerance;
        sum += d * d;
    }
    return std::sqrt(sum);
}

}  // namespace engine
