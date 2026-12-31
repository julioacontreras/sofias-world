#pragma once

// Made-up players for the body control tests.

#include <cmath>

#include "platform/BodyPose.h"

namespace engine::test {

struct Player {
    float lean = 0.0f;   // degrees, + to the player's right
    float rise = 0.0f;   // torso lengths above standing (negative: crouched)
    bool left_hand = false, right_hand = false;  // over the head
    float x = 0.67f;     // hips
    float torso = 0.25f;

    BodyPose pose(std::int64_t t) const {
        BodyPose p;
        p.captured_ns = t;
        const float a = lean * 3.14159265f / 180.0f;
        const float hip_y = 0.6f - rise * torso;
        // A point `up` along the spine and `side` to the player's right of it (the image's left).
        const auto at = [&](float up, float side) {
            return BodyPoint{x - torso * (up * std::sin(a) + side * std::cos(a)),
                             hip_y - torso * (up * std::cos(a) - side * std::sin(a)), 0.9f};
        };
        p[BodyJoint::Neck] = at(1.0f, 0.0f);
        p[BodyJoint::Nose] = at(1.35f, 0.0f);
        p[BodyJoint::LeftShoulder] = at(1.0f, -0.35f);
        p[BodyJoint::RightShoulder] = at(1.0f, 0.35f);
        p[BodyJoint::LeftElbow] = left_hand ? at(1.4f, -0.45f) : at(0.5f, -0.45f);
        p[BodyJoint::RightElbow] = right_hand ? at(1.4f, 0.45f) : at(0.5f, 0.45f);
        p[BodyJoint::LeftWrist] = left_hand ? at(1.9f, -0.4f) : at(0.05f, -0.45f);
        p[BodyJoint::RightWrist] = right_hand ? at(1.9f, 0.4f) : at(0.05f, 0.45f);
        p[BodyJoint::LeftHip] = at(0.0f, -0.2f);
        p[BodyJoint::RightHip] = at(0.0f, 0.2f);
        return p;
    }
};

// Height of a jump, 0.5 torso lengths at its top, t seconds after take-off; 0.5 s in the air.
inline float jump_height(float t) { return t < 0.0f || t > 0.5f ? 0.0f : 8.0f * t * (0.5f - t); }

}  // namespace engine::test
