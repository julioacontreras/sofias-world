#pragma once

// A hashed 3D grid of node positions (engine/navigation/README.md): neighbours within a radius
// for the connection generator, and the nearest node for queries. Cells are cubes of `cell`
// metres; each cell keeps its node ids sorted, and query() returns ids sorted, so results do not
// depend on the hash map's order (deterministic).
//
// Threading: not thread-safe. Queries do not allocate (they append to a caller's vector, which
// allocates only while it grows).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "navigation/NavTypes.h"

namespace engine::nav {

class NavSpatialIndex {
public:
    void reset(float cell);
    void clear();
    void insert(NodeId id, const glm::vec3& p);
    void remove(NodeId id, const glm::vec3& p);  // `p` must be the position it was inserted with

    // Appends every node within `radius` of `p` (3D) to `out`, ascending id order.
    void query(const glm::vec3& p, float radius, std::span<const NavNode> nodes, std::vector<NodeId>& out) const;
    // Any node within `radius` of `p`?
    bool any_within(const glm::vec3& p, float radius, std::span<const NavNode> nodes) const;
    // The node nearest to `p` within `max_distance` (ties: lowest id), or invalid. `accept(id)`
    // filters candidates (removed nodes are never in the index).
    template <typename Accept>
    NodeId nearest(const glm::vec3& p, float max_distance, std::span<const NavNode> nodes, Accept&& accept) const;

    float cell() const { return cell_; }
    std::size_t size() const { return size_; }

private:
    glm::ivec3 cell_of(const glm::vec3& p) const;
    static std::uint64_t key(const glm::ivec3& c);
    const std::vector<std::uint32_t>* find(const glm::ivec3& c) const;

    float cell_ = 2.0f;
    std::size_t size_ = 0;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> cells_;
};

template <typename Accept>
NodeId NavSpatialIndex::nearest(const glm::vec3& p, float max_distance, std::span<const NavNode> nodes,
                                Accept&& accept) const {
    if (size_ == 0 || !(max_distance > 0.0f)) return {};
    const glm::ivec3 c0 = cell_of(p);
    const int max_ring = static_cast<int>(std::ceil(max_distance / cell_)) + 1;
    NodeId best;
    float best_d2 = max_distance * max_distance;
    for (int ring = 0; ring <= max_ring; ++ring) {
        // Every node in a ring is at least (ring - 1) cells away: stop once that is beyond the best.
        const float ring_min = static_cast<float>(ring - 1) * cell_;
        if (ring > 0 && ring_min > 0.0f && ring_min * ring_min > best_d2) break;
        for (int z = -ring; z <= ring; ++z) {
            for (int y = -ring; y <= ring; ++y) {
                for (int x = -ring; x <= ring; ++x) {
                    if (std::max({std::abs(x), std::abs(y), std::abs(z)}) != ring) continue;
                    const std::vector<std::uint32_t>* ids = find(c0 + glm::ivec3(x, y, z));
                    if (ids == nullptr) continue;
                    for (std::uint32_t id : *ids) {
                        const glm::vec3 d = nodes[id].position - p;
                        const float d2 = glm::dot(d, d);
                        if (d2 > best_d2 || (d2 == best_d2 && best.valid() && id > best.value)) continue;
                        if (!accept(NodeId{id})) continue;
                        best = NodeId{id};
                        best_d2 = d2;
                    }
                }
            }
        }
    }
    return best;
}

}  // namespace engine::nav
