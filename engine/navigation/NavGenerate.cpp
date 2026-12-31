#include "navigation/NavGenerate.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace engine::nav {
namespace {

std::uint64_t mix(std::uint64_t x) {  // splitmix64 finalizer
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

float unit(std::uint64_t h) { return static_cast<float>(h >> 40) * (1.0f / 16777216.0f); }  // [0, 1)

}  // namespace

void NodeGenerator::begin(const NavigationDesc& desc, const glm::vec3& center, float radius) {
    desc_ = desc;
    min_ = desc.bounds_center - 0.5f * desc.bounds_size;
    max_ = desc.bounds_center + 0.5f * desc.bounds_size;
    const float s = std::max(desc.spacing, 1e-3f);
    nx_ = static_cast<std::uint32_t>(std::max(1.0f, std::ceil(desc.bounds_size.x / s)));
    nz_ = static_cast<std::uint32_t>(std::max(1.0f, std::ceil(desc.bounds_size.z / s)));
    total_ = desc.generate ? std::uint64_t{nx_} * nz_ : 0;
    next_ = 0;
    region_center_ = glm::vec2(center.x, center.z);
    region_radius_ = radius;
    truncated_ = false;
    added_ = 0;
}

glm::vec2 NodeGenerator::column_xz(std::uint32_t i, std::uint32_t j) const {
    const float s = desc_.spacing;
    glm::vec2 p(min_.x + (static_cast<float>(i) + 0.5f) * s, min_.z + (static_cast<float>(j) + 0.5f) * s);
    const std::uint64_t h = mix((std::uint64_t{j} << 32) ^ i ^ (std::uint64_t{desc_.seed} << 52));
    p.x += (unit(h) - 0.5f) * 2.0f * desc_.jitter * s;
    p.y += (unit(mix(h)) - 0.5f) * 2.0f * desc_.jitter * s;
    p.x = std::clamp(p.x, min_.x, max_.x);
    p.y = std::clamp(p.y, min_.z, max_.z);
    return p;
}

bool NodeGenerator::run(const SurfaceSource& source, NavGraph& graph, NavSpatialIndex& index, std::uint32_t columns) {
    const float max_slope = glm::radians(desc_.max_slope) + 1e-4f;
    const float lift = agent_lift(desc_);
    std::array<SurfaceHit, 64> hits;
    std::uint32_t processed = 0;
    while (next_ < total_ && (columns == 0 || processed < columns)) {
        const std::uint32_t j = static_cast<std::uint32_t>(next_ / nx_), i = static_cast<std::uint32_t>(next_ % nx_);
        ++next_;
        ++processed;
        const glm::vec2 xz = column_xz(i, j);
        if (region_radius_ > 0.0f && glm::distance(xz, region_center_) > region_radius_) continue;
        const std::uint32_t n = source.surfaces(xz.x, xz.y, max_.y, min_.y, hits);
        for (std::uint32_t k = 0; k < n; ++k) {
            const SurfaceHit& h = hits[k];
            if (h.point.y > max_.y || h.point.y < min_.y || !source.walkable(h.surface)) continue;
            const float slope = std::acos(std::clamp(h.normal.y, -1.0f, 1.0f));
            if (slope > max_slope) continue;
            if (desc_.min_distance > 0.0f && index.any_within(h.point, desc_.min_distance, graph.nodes())) continue;
            if (source.blocked(h.point, h.point, desc_.agent_radius, desc_.agent_height, lift)) continue;
            if (graph.node_count() >= desc_.max_nodes) {
                truncated_ = true;
                next_ = total_;
                return true;
            }
            NavNode node;
            node.position = h.point;
            node.slope = slope;
            node.kind = NodeKind::Generated;
            float water = 0.0f;
            if (source.water_height(h.point.x, h.point.z, water) && water - h.point.y > desc_.wade_depth) {
                node.flags = static_cast<std::uint8_t>(node.flags | kNodeWater);
            }
            const NodeId id = graph.add_node(node);
            if (!id.valid()) continue;
            index.insert(id, node.position);
            ++added_;
        }
    }
    return done();
}

}  // namespace engine::nav
