#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace engine {

// The joints of a person seen by the camera (--body-control). Left and right are the person's own.
enum class BodyJoint : std::uint8_t {
    Nose, Neck,
    LeftShoulder, RightShoulder, LeftElbow, RightElbow, LeftWrist, RightWrist,
    LeftHip, RightHip, LeftKnee, RightKnee, LeftAnkle, RightAnkle,
    Count
};
inline constexpr std::size_t kBodyJointCount = static_cast<std::size_t>(BodyJoint::Count);

// A joint's place in the image, in image heights on both axes (so angles are true): +x to the
// image's right, +y down. The image is not mirrored: a person's right hand is on its left.
struct BodyPoint {
    float x = 0.0f;
    float y = 0.0f;
    float confidence = 0.0f;  // 0 = not seen
};

struct BodyPose {
    std::array<BodyPoint, kBodyJointCount> joints{};
    float aspect = 4.0f / 3.0f;    // image width / height: x is in [0, aspect]
    std::int64_t captured_ns = 0;  // when the image was taken, on the clock of whoever reads the pose

    BodyPoint& operator[](BodyJoint j) { return joints[static_cast<std::size_t>(j)]; }
    const BodyPoint& operator[](BodyJoint j) const { return joints[static_cast<std::size_t>(j)]; }
};

}  // namespace engine
