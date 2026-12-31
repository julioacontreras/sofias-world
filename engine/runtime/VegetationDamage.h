#pragma once

// Wind and blasts on a scene's vegetation (README "Vegetation", "Falling trees"). GameSession
// owns one; it lives while the scene runs and starts over with every scene.
//
//   Removed instances: a bit per instance (vegetation::RemovedMask) over every drawn layer's
//     instances in order (the scattered layers, the static layers, the foliage: the renderer's
//     buffer). The renderer skips them; the trunk colliders follow (a tile is cooked again
//     without them, the pool skips them).
//   Fallen trees: an instance that falls becomes a dynamic rigid body (a trunk capsule and a
//     crown capsule, from the layer's collider and its model's bounds), drawn as a mesh of the
//     layer's model. At most FallenDesc::budget at once: a newer fall takes the oldest body, and
//     that tree sinks into the ground over two seconds. Trees at rest sink after `linger` s.
//   Blasts (vegetation.blast): within the radius, instances of falling layers fall away from
//     the centre when the push beats their resistance (simulation/VegetationFall.h); small plants
//     are torn away in the core. Each blast also sends a wave through the vegetation (shaders).
//   Wind: ten times a second, the trees of layers with fall.wind within kWindReach of the camera
//     are tested against the local wind (gusts included); at most kWindFallsPerSecond fall.
//
// Main thread only. Bodies are created when a tree falls (not per frame); nothing is allocated
// per frame once the lists have grown.

#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "physics/PhysicsTypes.h"
#include "rendering/RenderWorld.h"
#include "runtime/SceneVegetation.h"
#include "simulation/VegetationFall.h"
#include "simulation/Wind.h"

namespace engine {

class PhysicsWorld;

class VegetationDamage {
public:
    static constexpr float kCell = 16.0f;              // m: the lookup grid
    static constexpr float kWindReach = 150.0f;        // m around the camera
    static constexpr float kWindInterval = 0.1f;       // s between wind tests
    static constexpr float kWindFallsPerSecond = 3.0f;
    static constexpr std::uint32_t kMaxFallsPerBlast = 16;  // bodies; the rest are removed
    static constexpr float kBodyReach = 120.0f;        // m: farther trees fall without a body
    static constexpr float kSinkSeconds = 2.0f;

    // A drawn layer's model (its slot in Build::instances).
    struct LayerModel {
        RenderModelId model = kInvalidRenderModel;
        glm::vec3 bounds_min{0.0f}, bounds_max{0.0f};  // model space
        bool has_bounds = false;
    };
    enum class Cause : std::uint8_t { Blast, Wind, Felled };
    struct Event {
        std::uint32_t layer = 0;  // slot in Build::instances
        glm::vec3 position{0.0f};
        Cause cause = Cause::Blast;
        bool fell = true;  // false: torn away (removed)
    };
    struct BlastResult {
        std::uint32_t felled = 0, removed = 0;
    };

    VegetationDamage() = default;
    VegetationDamage(const VegetationDamage&) = delete;
    VegetationDamage& operator=(const VegetationDamage&) = delete;

    // `world` may be null (no physics: trees are removed instead of falling). `tile_bodies`:
    // the static body of each Build::colliders tile (same order; invalid = none). `owner`: the
    // bodies' user data (the terrain entity).
    void start(const SceneVegetation::Build& build, const vegetation::FallenDesc& fallen, std::vector<LayerModel> models,
               PhysicsWorld* world, std::uint64_t owner, float friction, std::vector<BodyId> tile_bodies);
    void stop();
    bool active() const { return build_ != nullptr; }
    // The static trunk tiles' bodies it was started with (the caller created them).
    const std::vector<BodyId>& tile_bodies() const { return tile_bodies_; }

    BlastResult blast(const glm::vec3& center, float radius, float strength, const glm::vec3& eye);
    // Fells every tree (layers with `fall` or a trunk collider) within `radius` of `point`,
    // toward `direction` (horizontal; zero = away from `point`). Returns how many fell.
    std::uint32_t fell(const glm::vec3& point, float radius, const glm::vec3& direction, const glm::vec3& eye);
    void restore();

    // After each physics step: the bodies' poses (interpolated between steps when drawn).
    void fixed_step(float dt);
    // Every frame: blast waves age, resting trees linger and sink, the wind fells trees.
    void update(float dt, const wind::WindDesc& wind, const wind::WindPhase& phase, const glm::vec3& eye);
    // The mask, the waves and the fallen trees (meshes) for this frame; `alpha` between steps.
    void append_render(RenderWorld& out, float alpha) const;

    const vegetation::RemovedMask& removed() const { return mask_; }
    std::uint32_t fallen() const { return fallen_total_; }  // trees that fell since the start (or restore)
    std::uint32_t bodies() const { return static_cast<std::uint32_t>(trees_.size()); }
    // True once after a change of the trunks (the trunk pool must look again).
    bool take_trunks_changed() {
        const bool c = trunks_changed_;
        trunks_changed_ = false;
        return c;
    }
    std::vector<Event>& events() { return events_; }  // the caller clears it

private:
    struct Tree {
        BodyId body;
        std::uint32_t instance = 0;
        std::uint32_t layer = 0;
        float scale = 1.0f;
        glm::vec3 position{0.0f}, previous_position{0.0f};
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f}, previous_rotation{1.0f, 0.0f, 0.0f, 0.0f};
        float resting = 0.0f;  // seconds asleep
        std::uint64_t order = 0;
    };
    struct Ghost {  // a fallen tree sinking into the ground (no body)
        std::uint32_t layer = 0;
        float scale = 1.0f;
        glm::vec3 position{0.0f};
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
        float age = 0.0f;
        float depth = 1.0f;  // metres it sinks
    };
    struct Blast {
        RenderBlast wave;
    };

    std::uint32_t layer_of(std::uint32_t instance) const;
    const vegetation::ModelLayer& layer_desc(std::uint32_t slot) const;
    const vegetation::Instance& instance_at(std::uint32_t slot, std::uint32_t instance) const;
    void ensure_grid();
    template <typename F>
    void for_each_near(const glm::vec3& p, float radius, F&& f) const;
    // Marks the instance removed and takes its trunk collider away. False when it already was.
    bool remove(std::uint32_t instance);
    // Fells the instance: a body falling toward `direction` with `speed` m/s at the crown.
    void topple(std::uint32_t instance, const glm::vec3& direction, float speed, Cause cause);
    void rebuild_dirty_tiles();
    const CookedShapeRef& tree_shape(std::uint32_t layer, float scale, float& mass, float& height, float& lift);
    void to_ghost(const Tree& t);

    const SceneVegetation::Build* build_ = nullptr;
    vegetation::FallenDesc desc_;
    std::vector<LayerModel> models_;
    PhysicsWorld* world_ = nullptr;
    std::uint64_t owner_ = 0;
    float friction_ = 0.8f;
    std::vector<std::uint32_t> first_;  // per layer slot: its first instance
    vegetation::RemovedMask mask_;
    // Lookup grid of every instance a blast or a felling can touch (built on first use).
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> grid_;
    bool grid_built_ = false;
    // The trees the wind can fell, by cell (built at start when a layer has fall.wind).
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> wind_grid_;
    float min_wind_ = 0.0f;  // the lowest fall.wind of those layers
    float wind_timer_ = 0.0f;
    float wind_tokens_ = 0.0f;
    // Trunk colliders: the tile of each instance with a capsule in a tile.
    std::vector<BodyId> tile_bodies_;
    std::unordered_map<std::uint32_t, std::uint32_t> tile_of_;
    std::vector<std::uint8_t> tile_dirty_;
    bool trunks_changed_ = false;
    std::vector<Tree> trees_;
    std::vector<Ghost> ghosts_;
    std::vector<Blast> blasts_;
    std::vector<Event> events_;
    std::unordered_map<std::uint64_t, CookedShapeRef> shapes_;
    std::unordered_map<std::uint64_t, glm::vec3> shape_info_;  // mass, height, lift
    std::uint64_t next_order_ = 0;
    std::uint32_t fallen_total_ = 0;
    std::vector<std::pair<float, std::uint32_t>> scratch_;
};

}  // namespace engine
