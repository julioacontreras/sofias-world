#include "animation/SpringBones.h"

#include <algorithm>
#include <cmath>
#include <format>

#include "animation/AnimationInstance.h"
#include "animation/Ik.h"

namespace engine::anim {
namespace {

constexpr float kTwoPi = 6.28318530718f;
constexpr float kStep = 1.0f / 240.0f;   // s: longest substep
constexpr float kMaxPause = 0.25f;       // s: longer frames reset the chains
constexpr float kTipFrequency = 0.7f;    // the last bone's share of the chain's frequency

glm::quat rotation_of(const glm::mat4& m) {
    glm::mat3 r(m);
    for (int c = 0; c < 3; ++c) {
        const float len = glm::length(r[c]);
        r[c] = len > 0.0f ? r[c] / len : glm::vec3(c == 0, c == 1, c == 2);
    }
    return glm::normalize(glm::quat_cast(r));
}

}  // namespace

void SpringBones::bind(const AnimationSet& set, std::vector<std::string>& messages) {
    const Skeleton& sk = set.skeleton;
    bones_.clear();
    first_ = true;
    for (std::size_t c = 0; c < desc_.chains.size(); ++c) {
        const SpringChainDesc& d = desc_.chains[c];
        const std::size_t start = bones_.size();
        const std::size_t n = d.bones.size();
        bool ok = n > 0;
        for (std::size_t i = 0; ok && i < n; ++i) {
            const std::int32_t j = sk.find(d.bones[i]);
            if (j < 0) {
                messages.push_back(std::format("springs.{}: the skeleton has no bone \"{}\"; chain off", d.name, d.bones[i]));
                ok = false;
                break;
            }
            if (i > 0 && sk.parents[static_cast<std::size_t>(j)] != static_cast<std::int32_t>(bones_.back().joint)) {
                messages.push_back(std::format("springs.{}: \"{}\" is not the parent of \"{}\"; chain off", d.name,
                                               d.bones[i - 1], d.bones[i]));
                ok = false;
                break;
            }
            Bone b;
            b.joint = static_cast<std::uint32_t>(j);
            b.chain = static_cast<std::uint32_t>(c);
            b.root = i == 0;
            const float t = n > 1 ? static_cast<float>(i) / static_cast<float>(n - 1) : 0.0f;
            b.omega = kTwoPi * d.frequency * (1.0f + (kTipFrequency - 1.0f) * t);
            // The skeleton does not say where the last bone ends: as far as it is from its parent.
            b.tail_local = sk.rest[static_cast<std::size_t>(j)].translation;
            if (!(glm::length(b.tail_local) > 0.0f)) b.tail_local = glm::vec3(0.0f, 0.1f, 0.0f);
            if (i > 0) bones_.back().next = j;
            bones_.push_back(b);
        }
        if (!ok) bones_.resize(start);
    }
}

void SpringBones::apply(AnimationInstance& inst, const glm::mat4& world, float dt) {
    if (bones_.empty() || !inst.bound() || inst.model_matrices().empty()) return;
    const Skeleton& sk = inst.set()->skeleton;
    const std::span<JointPose> local = inst.edit_local_pose();
    const std::span<const glm::mat4> model = inst.model_matrices();  // the animated pose until refresh_model()
    const glm::mat4 inv = glm::inverse(world);
    const glm::vec3 origin = glm::vec3(world[3]);
    const glm::vec3 moved = origin - origin_;
    origin_ = origin;
    const bool restart = first_ || dt > kMaxPause || glm::length(moved) > 1.0f + 30.0f * dt;
    first_ = false;

    glm::vec3 head(0.0f);          // this bone's head with the bones above it turned (model space)
    glm::quat parent(1, 0, 0, 0);  // the turned parent's rotation (model space)
    float reach = 0.0f;            // chain length up to this bone's tail (world)
    for (Bone& b : bones_) {
        const SpringChainDesc& d = desc_.chains[b.chain];
        const glm::mat4& m = model[b.joint];
        const glm::vec3 animated_head = glm::vec3(m[3]);
        const glm::vec3 animated_tail =
            b.next >= 0 ? glm::vec3(model[static_cast<std::size_t>(b.next)][3]) : glm::vec3(m * glm::vec4(b.tail_local, 1.0f));
        if (b.root) {
            head = animated_head;
            const std::int32_t p = sk.parents[b.joint];
            parent = p >= 0 ? rotation_of(model[static_cast<std::size_t>(p)]) : glm::quat(1, 0, 0, 0);
            reach = 0.0f;
        }
        const glm::vec3 target = glm::vec3(world * glm::vec4(animated_tail, 1.0f));
        reach += glm::length(glm::vec3(world * glm::vec4(animated_tail - animated_head, 0.0f)));

        if (restart) {
            b.position = b.target = target;
            b.velocity = glm::vec3(0.0f);
        } else if (dt > 0.0f) {
            // The share of the entity's movement the chain does not feel carries it along.
            const glm::vec3 carried = moved * (1.0f - d.inertia);
            b.position += carried;
            b.target += carried;
            const glm::vec3 speed = (target - b.target) / dt;
            const int steps = std::max(1, static_cast<int>(std::ceil(dt / kStep)));
            const float h = dt / static_cast<float>(steps);
            const float k = b.omega * b.omega, c = 2.0f * d.damping * b.omega;
            for (int s = 0; s < steps; ++s) {
                const glm::vec3 at = b.target + speed * (h * static_cast<float>(s));
                // Semi-implicit Euler with implicit damping: stable for any damping ratio.
                b.velocity = (b.velocity + h * (k * (at - b.position) + c * speed)) / (1.0f + h * c);
                b.position += b.velocity * h;
            }
            b.target = target;
            // Never further from the animated tail than the chain is long.
            const glm::vec3 off = b.position - target;
            const float distance = glm::length(off);
            if (distance > reach && distance > 0.0f) {
                const glm::vec3 dir = off / distance;
                b.position = target + dir * reach;
                b.velocity -= dir * std::max(0.0f, glm::dot(b.velocity - speed, dir));
            }
        }

        const glm::vec3 bone = animated_tail - animated_head;
        const glm::vec3 wanted = glm::vec3(inv * glm::vec4(b.position, 1.0f)) - head;
        const float bone_length = glm::length(bone), wanted_length = glm::length(wanted);
        glm::quat turn(1, 0, 0, 0);
        if (bone_length > 1e-6f && wanted_length > 1e-6f && d.max_angle > 0.0f) {
            const float cosine = std::clamp(glm::dot(bone, wanted) / (bone_length * wanted_length), -1.0f, 1.0f);
            const float limited = d.max_angle * std::tanh(std::acos(cosine) / d.max_angle) * d.weight;
            turn = rotation_between(bone, wanted, limited);
        }
        const glm::quat global = glm::normalize(turn * rotation_of(m));
        local[b.joint].rotation = glm::normalize(glm::inverse(parent) * global);
        parent = global;
        head += turn * bone;
    }
    inst.refresh_model();
    inst.refresh_skinning();
}

}  // namespace engine::anim
