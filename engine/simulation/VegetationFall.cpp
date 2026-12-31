#include "simulation/VegetationFall.h"

#include <algorithm>

#include <glm/gtc/matrix_transform.hpp>
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/quaternion.hpp>

namespace engine::vegetation {

namespace {

std::uint32_t mix(std::uint32_t h) {
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}

}  // namespace

float fall_resistance(std::uint32_t seed) {
    const std::uint32_t h = mix(seed ^ 0x5bd1e995u);
    return 0.8f + 0.4f * static_cast<float>(h >> 8) * (1.0f / 16777216.0f);
}

float blast_push(float d, float radius, float strength) {
    if (!(radius > 0.0f) || d >= radius) return 0.0f;
    return strength * (1.0f - std::max(d, 0.0f) / radius);
}

bool wind_fells(const FallDesc& fall, std::uint32_t seed, float speed) {
    if (!fall.enabled || !(fall.wind > 0.0f)) return false;
    return speed >= fall.wind * fall_resistance(seed);
}

BlastEffect blast_effect(const ModelLayer& layer, std::uint32_t seed, float d, float radius, float strength) {
    const BlastMode mode = layer.blast_mode();
    if (mode == BlastMode::None) return BlastEffect::None;
    if (mode == BlastMode::Remove && d > kRemoveCore * radius) return BlastEffect::None;
    const float resistance = (layer.fall.enabled ? layer.fall.strength : 1.0f) * fall_resistance(seed);
    if (blast_push(d, radius, strength) < resistance) return BlastEffect::None;
    return mode == BlastMode::Fall ? BlastEffect::Fall : BlastEffect::Remove;
}

glm::quat instance_rotation(const Instance& in) {
    const glm::quat yaw = glm::angleAxis(in.yaw, glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::vec3 up = glm::normalize(glm::vec3(in.tilt_x, 1.0f, in.tilt_z));
    const glm::quat tilt = glm::rotation(glm::vec3(0.0f, 1.0f, 0.0f), up);
    return tilt * yaw;
}

glm::mat4 instance_matrix(const Instance& in) {
    return glm::translate(glm::mat4(1.0f), in.position) * glm::mat4_cast(instance_rotation(in)) *
           glm::scale(glm::mat4(1.0f), glm::vec3(in.scale));
}

void RemovedMask::resize(std::uint32_t instances) {
    count_ = instances;
    words_.assign((instances + 31u) / 32u, 0u);
    removed_ = 0;
    ++version_;
}

bool RemovedMask::set(std::uint32_t i) {
    if (i >= count_) return false;
    std::uint32_t& w = words_[i >> 5];
    const std::uint32_t bit = 1u << (i & 31u);
    if ((w & bit) != 0u) return false;
    w |= bit;
    ++removed_;
    ++version_;
    return true;
}

void RemovedMask::clear() {
    if (removed_ == 0) return;
    std::fill(words_.begin(), words_.end(), 0u);
    removed_ = 0;
    ++version_;
}

}  // namespace engine::vegetation
