#pragma once

// Spring bones: secondary motion of hair, tails, straps and ears. A chain of bones follows its
// animated pose like a damped spring, in world space: it lags behind when the character turns,
// starts, stops, jumps or lands, swings past and settles. Applied to an AnimationInstance's pose
// after its clips and IK (SceneAnimation::update), on top of whatever the clips do to the bones.
//
// Model. Every bone has a particle at its tail (the next bone of the chain; the last bone's tail
// continues it by its own length). The particle is pulled to the tail's animated position with a
// natural frequency (Hz) and a damping ratio, relative to that position's velocity: standing
// still or moving evenly, the pose is exactly the animated one. Bones then turn toward their
// particles; they never stretch. The angle to the animated direction approaches `max_angle`
// smoothly and never passes it. There is no collision: keep max_angle small near the body.
//
// Fixed small substeps make the result nearly independent of the frame rate. A jump of the entity
// (a respawn) or a long pause resets the chain to the animated pose.
//
// bind() resolves bone names (allocates; problems go to `messages`), apply() does not allocate.

#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "animation/AnimationData.h"

namespace engine::anim {

class AnimationInstance;

struct SpringChainDesc {
    std::string name;
    std::vector<std::string> bones;  // root to tip, each the parent of the next
    float frequency = 2.5f;          // Hz at the root bone; the tip swings at 0.7 of it
    float damping = 0.35f;           // damping ratio: 1 does not swing past, 0 never settles
    float inertia = 1.0f;            // share of the entity's own movement the chain feels, 0 to 1
    float max_angle = 0.7854f;       // radians (45 degrees) from the animated direction
    float weight = 1.0f;             // 0: the animated pose, 1: the spring
};

struct SpringDesc {
    std::vector<SpringChainDesc> chains;
    bool empty() const { return chains.empty(); }
};

class SpringBones {
public:
    void set_desc(SpringDesc desc) { desc_ = std::move(desc); }
    const SpringDesc& desc() const { return desc_; }

    // Resolves the bones against `set`'s skeleton. A chain with an unknown bone, or whose bones
    // are not parent and child, is off (one message each).
    void bind(const AnimationSet& set, std::vector<std::string>& messages);
    bool active() const { return !bones_.empty(); }
    // The next apply() starts at the animated pose.
    void reset() { first_ = true; }

    // Advances the springs by dt and turns the bones of the instance's last evaluated pose.
    // `world`: the model's world matrix this frame.
    void apply(AnimationInstance& instance, const glm::mat4& world, float dt);

private:
    struct Bone {
        std::uint32_t joint = 0;
        std::uint32_t chain = 0;
        bool root = false;            // first bone of its chain
        glm::vec3 tail_local{0.0f};   // the tail in the joint's frame; unused when `next` >= 0
        std::int32_t next = -1;       // joint at the tail, or -1 for the last bone
        float omega = 0.0f;           // rad/s
        glm::vec3 position{0.0f};     // particle, world
        glm::vec3 velocity{0.0f};
        glm::vec3 target{0.0f};       // the animated tail last frame, world
    };
    SpringDesc desc_;
    std::vector<Bone> bones_;  // chain after chain, root to tip
    glm::vec3 origin_{0.0f};   // the entity's position last frame
    bool first_ = true;
};

}  // namespace engine::anim
