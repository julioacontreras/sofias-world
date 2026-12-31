#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "platform/BodyPose.h"

namespace engine {

// What a player can record a pose of their own for. An action without a pose keeps its gesture
// (BodyGestures.h).
enum class BodyAction : std::uint8_t { WalkLeft, WalkRight, RunLeft, RunRight, Jump, Use, Again, Count };
inline constexpr std::size_t kBodyActionCount = static_cast<std::size_t>(BodyAction::Count);

using BodyActions = std::array<std::optional<BodyPose>, kBodyActionCount>;

// How different two poses are: 0 = equal, below 1 = the same pose for a person who repeats it.
// Compares the lean of the torso and the arms and legs measured in torso lengths, so neither the
// place in the picture nor the distance to the camera matters. A limb that is not seen in both poses
// does not count. Infinite if either lacks the neck or the hips.
float body_difference(const BodyPose& a, const BodyPose& b, float min_confidence = 0.3f);

}  // namespace engine
