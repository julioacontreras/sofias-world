#pragma once

// What fells or removes vegetation instances (README "Vegetation", "Falling trees"): the rules
// shared by the session (runtime/VegetationDamage.h) and the tests. Plain math: no physics,
// GPU, Lua or JSON types.
//
//   - Each instance gets a resistance factor between 0.8 and 1.2 from a hash of its seed, so a
//     storm or a blast fells the weaker trees first and never a whole stand at once.
//   - Wind: an instance of a layer with fall.wind > 0 falls when the local wind speed (the wind
//     field at mid-height, gusts and swirls included) reaches fall.wind times its factor.
//   - Blasts: a blast of strength S and radius R pushes with S x (1 - d / R) at distance d;
//     an instance falls (or is removed) when that reaches its layer's fall.strength times its
//     factor. Removable layers (BlastMode::Remove) are only torn away in the core
//     (kRemoveCore x R), where the push is strongest.

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "simulation/VegetationDesc.h"

namespace engine::vegetation {

inline constexpr float kRemoveCore = 0.35f;  // share of a blast's radius that removes small plants

// 0.8 .. 1.2, from the instance's seed (deterministic).
float fall_resistance(std::uint32_t seed);

// The push of a blast at distance `d` (0 beyond the radius).
float blast_push(float d, float radius, float strength);

// True when the wind `speed` (m/s) fells an instance of `fall` with `seed`.
bool wind_fells(const FallDesc& fall, std::uint32_t seed, float speed);

// What a blast does to an instance of `layer` at distance `d` from its centre.
enum class BlastEffect : std::uint8_t { None, Fall, Remove };
BlastEffect blast_effect(const ModelLayer& layer, std::uint32_t seed, float d, float radius, float strength);

// The instance's rotation (yaw about +Y, then the tilt of +Y toward its up axis), as the
// vegetation shaders build it (vegRotate in shaders/include/vegetation_common.slang).
glm::quat instance_rotation(const Instance& in);
// Model space -> world of an instance (position, rotation, uniform scale).
glm::mat4 instance_matrix(const Instance& in);

// A bit per instance: set = removed (fallen or torn away). The renderer skips set instances.
class RemovedMask {
public:
    void resize(std::uint32_t instances);
    std::uint32_t size() const { return count_; }
    bool test(std::uint32_t i) const { return i < count_ && (words_[i >> 5] >> (i & 31u) & 1u) != 0u; }
    // True when it changed.
    bool set(std::uint32_t i);
    void clear();
    std::uint32_t removed() const { return removed_; }
    const std::vector<std::uint32_t>& words() const { return words_; }
    std::uint64_t version() const { return version_; }  // changes with every edit

private:
    std::vector<std::uint32_t> words_;
    std::uint32_t count_ = 0;
    std::uint32_t removed_ = 0;
    std::uint64_t version_ = 0;
};

}  // namespace engine::vegetation
