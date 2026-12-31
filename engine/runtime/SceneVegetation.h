#pragma once

// The CPU side of a scene's vegetation (Phase 9c): the model layers scattered over the terrain
// (simulation/VegetationScatter.h), on the job system while the scene loads, after the terrain's
// heights are built. Shared read-only with the renderer (SceneRenderAssets::vegetation).
// GameSession owns one.
//
//   prepare(scene, terrain)  the pending scene's scatter: reuses the current one when nothing it
//                            depends on changed (terrain heights, layer rules, sea level), else
//                            starts a build on a worker. True once it is ready (or the scene has
//                            no vegetation). The scene swap waits for it, like the terrain.
//   activate()               the prepared scatter becomes the running scene's (at the swap).
//   rescatter(...)           a new scatter of the running scene's layers on new heights and with
//                            placement masks (Lua terrain.set_heights / vegetation.set_mask), on a
//                            worker; take_rescattered() makes it the active one once it is done.
//
// Threading: main thread only; the job touches only its own Build.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "physics/PhysicsTypes.h"
#include "simulation/TerrainDesc.h"
#include "simulation/VegetationDesc.h"
#include "simulation/VegetationScatter.h"

namespace engine {

class JobSystem;
class Scene;
struct ModelData;

class SceneVegetation {
public:
    static constexpr float kColliderTile = 128.0f;  // metres
    static constexpr float kPoolCell = 16.0f;       // metres (pooled trunks)
    // A terrain to scatter on (the main one is given to prepare() separately).
    struct Ground {
        std::shared_ptr<const terrain::TerrainHeightfield> heights;
        std::uint64_t version = 0;
        terrain::TerrainMaterial material;
        glm::vec3 origin{0.0f};
        float beach_height = 0.0f;
        friend bool operator==(const Ground&, const Ground&) = default;
    };
    // Static layers (README "Impostors", "mesh_renderer entities"): mesh_renderer entities with an
    // impostor, grouped by model and settings, drawn as vegetation layers after the scattered
    // ones (no terrain needed). Instances come from the entities' poses at load.
    struct StaticLayer {
        vegetation::ModelLayer layer;
        std::vector<vegetation::Instance> instances;
        std::vector<std::uint32_t> entities;  // entt ids, same order as `instances`
        friend bool operator==(const StaticLayer&, const StaticLayer&) = default;
    };
    // A mesh_renderer entity with a `foliage` component (README "Vegetation", "Foliage on meshes"):
    // its model's triangles get the foliage layers, scattered in world space on the worker.
    struct MeshHost {
        std::uint32_t entity = 0;           // entt id
        std::string model;                  // normalized game path
        std::uint64_t model_version = 0;    // the asset's load version
        std::filesystem::path file;         // read again when `data` is null (released after an upload)
        std::shared_ptr<const ModelData> data;  // decoded model, while the asset manager holds it; not part of the key
        std::int32_t mesh_index = -1;       // mesh_renderer.mesh (-1 = whole model)
        std::string mesh_name;
        glm::mat4 world{1.0f};
        vegetation::FoliageDesc desc;
        bool operator==(const MeshHost& o) const {
            return entity == o.entity && model == o.model && model_version == o.model_version && file == o.file &&
                   mesh_index == o.mesh_index && mesh_name == o.mesh_name && world == o.world && desc == o.desc;
        }
    };
    // The foliage layers of every host, merged by layer (same model and settings): one drawn
    // layer each, after the static layers in `instances`.
    struct FoliageLayer {
        vegetation::ModelLayer layer;
        std::uint32_t entity = 0;       // a host that has the layer (its Foliage::models holds the model)
        std::uint32_t layer_index = 0;  // the layer's index in that host's foliage
        std::uint32_t hosts = 0;        // hosts that have it
    };
    struct Build {
        // Inputs (the key).
        std::vector<vegetation::ModelLayer> layers;
        std::uint32_t seed = 0;
        std::uint64_t terrain_version = 0;
        terrain::TerrainMaterial material;
        glm::vec3 origin{0.0f};
        vegetation::WaterLine water;
        std::shared_ptr<const terrain::TerrainHeightfield> heights;
        // Several terrains (README "Several terrains"): the other terrains the layers are also
        // scattered on, with the same rules (instances of every terrain in one list per layer).
        std::vector<Ground> more;
        vegetation::TrunkPool trunks;  // pooled near the player instead of static tiles
        std::vector<StaticLayer> statics;  // after `layers` in `instances`
        vegetation::Distribution distribution = vegetation::Distribution::Grid;
        std::vector<MeshHost> hosts;       // foliage on meshes
        // Placement masks of the terrain layers (index = layer; null = none), from Lua.
        std::vector<std::shared_ptr<const vegetation::PlacementMask>> masks;
        // Outputs of the foliage: one drawn layer each, after `statics` in `instances`.
        std::vector<FoliageLayer> foliage;
        std::uint64_t foliage_triangles = 0;
        double foliage_ms = 0.0;  // of build_ms
        JobSystem* jobs = nullptr;  // the foliage's hosts scatter in parallel on it (not part of the key)
        // Outputs.
        std::uint64_t version = 0;
        std::atomic<bool> done{false};
        std::vector<std::shared_ptr<const std::vector<vegetation::Instance>>> instances;  // per layer, then per static layer
        std::uint64_t total = 0;
        // Trunk colliders of the layers that have one: upright capsules grouped by square
        // tiles of kColliderTile metres, one static compound shape per tile placed at `origin`.
        struct ColliderTile {
            glm::vec3 origin{0.0f};
            CookedShapeRef shape;
            // Its capsules (relative to `origin`) and their instances (index into every layer's
            // instances in order, as the renderer's buffer: README "Falling trees"), so a tile
            // can be cooked again without the trunks that fell.
            std::vector<CapsulePlacement> capsules;
            std::vector<std::uint32_t> instances;
        };
        std::vector<ColliderTile> colliders;
        std::uint64_t collider_capsules = 0;
        // Pooled trunks (trunks.enabled): every trunk's capsule, bucketed by square cells of
        // kPoolCell metres for the nearest-trunk queries (runtime/VegetationColliderPool.h).
        struct TrunkCells {
            glm::ivec2 first{0};  // cell coordinates of the first cell
            glm::ivec2 count{0};
            std::vector<std::uint32_t> starts;  // per cell (row-major), then one past the end
            std::vector<CapsulePlacement> trunks;
            std::vector<std::uint32_t> instances;  // per trunk: its instance (as ColliderTile::instances)
        };
        TrunkCells trunk_cells;
        double build_ms = 0.0;
        bool logged = false;
    };

    SceneVegetation() = default;
    ~SceneVegetation();
    SceneVegetation(const SceneVegetation&) = delete;
    SceneVegetation& operator=(const SceneVegetation&) = delete;

    // `heights`: the pending scene's terrain heights (null: no terrain, so no scattered layers),
    // `terrain_version` their build, `origin` their world placement; `water` the sea and beach.
    bool prepare(const Scene& scene, std::shared_ptr<const terrain::TerrainHeightfield> heights,
                 std::uint64_t terrain_version, const terrain::TerrainMaterial& material, const glm::vec3& origin,
                 const vegetation::WaterLine& water, JobSystem* jobs, std::vector<Ground> more = {},
                 std::vector<StaticLayer> statics = {}, std::vector<MeshHost> hosts = {});
    void wait();
    void activate();
    void clear();

    const Build* active() const { return active_ && active_->done ? active_.get() : nullptr; }

    // A new scatter of the active build's layers on `heights` (null = the active ones) with these
    // masks (per terrain layer, by index; shorter = none for the rest). False when there is no
    // active build. While one is in flight, a new call waits for it first.
    bool rescatter(std::shared_ptr<const terrain::TerrainHeightfield> heights, std::uint64_t terrain_version,
                   std::vector<std::shared_ptr<const vegetation::PlacementMask>> masks, JobSystem* jobs);
    bool rescattering() const { return rescatter_ != nullptr; }
    // When the rescatter in flight is done: it becomes the active build (returned); else null.
    const Build* take_rescattered();
    const Build* prepared() const { return prepared_ && prepared_->done ? prepared_.get() : nullptr; }

private:
    static void run(Build& b);
    static void scatter_foliage(Build& b, vegetation::ExclusionGrid* exclusion);
    static void build_colliders(Build& b);

    std::shared_ptr<Build> active_;
    std::shared_ptr<Build> prepared_;
    std::shared_ptr<Build> building_;
    std::shared_ptr<Build> rescatter_;  // a run-time scatter in flight (rescatter)
    std::uint64_t next_version_ = 1;
};

}  // namespace engine
