#include "navigation/NavSpatialIndex.h"

#include <algorithm>
#include <cmath>

namespace engine::nav {

void NavSpatialIndex::reset(float cell) {
    clear();
    cell_ = cell > 1e-3f ? cell : 1e-3f;
}

void NavSpatialIndex::clear() {
    cells_.clear();
    size_ = 0;
}

glm::ivec3 NavSpatialIndex::cell_of(const glm::vec3& p) const {
    return glm::ivec3(static_cast<int>(std::floor(p.x / cell_)), static_cast<int>(std::floor(p.y / cell_)),
                      static_cast<int>(std::floor(p.z / cell_)));
}

std::uint64_t NavSpatialIndex::key(const glm::ivec3& c) {
    // 21 bits per axis (about +-1 million cells), two's complement folded into the field.
    const auto f = [](int v) { return static_cast<std::uint64_t>(static_cast<std::uint32_t>(v) & 0x1FFFFFu); };
    return f(c.x) | (f(c.y) << 21) | (f(c.z) << 42);
}

const std::vector<std::uint32_t>* NavSpatialIndex::find(const glm::ivec3& c) const {
    const auto it = cells_.find(key(c));
    return it != cells_.end() ? &it->second : nullptr;
}

void NavSpatialIndex::insert(NodeId id, const glm::vec3& p) {
    std::vector<std::uint32_t>& ids = cells_[key(cell_of(p))];
    // Ids arrive ascending almost always; keep each cell sorted for deterministic visits.
    ids.insert(std::upper_bound(ids.begin(), ids.end(), id.value), id.value);
    ++size_;
}

void NavSpatialIndex::remove(NodeId id, const glm::vec3& p) {
    const auto it = cells_.find(key(cell_of(p)));
    if (it == cells_.end()) return;
    std::vector<std::uint32_t>& ids = it->second;
    const auto at = std::lower_bound(ids.begin(), ids.end(), id.value);
    if (at == ids.end() || *at != id.value) return;
    ids.erase(at);
    --size_;
    if (ids.empty()) cells_.erase(it);
}

void NavSpatialIndex::query(const glm::vec3& p, float radius, std::span<const NavNode> nodes,
                            std::vector<NodeId>& out) const {
    const std::size_t first = out.size();
    const glm::ivec3 lo = cell_of(p - glm::vec3(radius)), hi = cell_of(p + glm::vec3(radius));
    const float r2 = radius * radius;
    for (int z = lo.z; z <= hi.z; ++z) {
        for (int y = lo.y; y <= hi.y; ++y) {
            for (int x = lo.x; x <= hi.x; ++x) {
                const std::vector<std::uint32_t>* ids = find({x, y, z});
                if (ids == nullptr) continue;
                for (std::uint32_t id : *ids) {
                    const glm::vec3 d = nodes[id].position - p;
                    if (glm::dot(d, d) <= r2) out.push_back(NodeId{id});
                }
            }
        }
    }
    std::sort(out.begin() + static_cast<std::ptrdiff_t>(first), out.end());
}

bool NavSpatialIndex::any_within(const glm::vec3& p, float radius, std::span<const NavNode> nodes) const {
    const glm::ivec3 lo = cell_of(p - glm::vec3(radius)), hi = cell_of(p + glm::vec3(radius));
    const float r2 = radius * radius;
    for (int z = lo.z; z <= hi.z; ++z) {
        for (int y = lo.y; y <= hi.y; ++y) {
            for (int x = lo.x; x <= hi.x; ++x) {
                const std::vector<std::uint32_t>* ids = find({x, y, z});
                if (ids == nullptr) continue;
                for (std::uint32_t id : *ids) {
                    const glm::vec3 d = nodes[id].position - p;
                    if (glm::dot(d, d) < r2) return true;
                }
            }
        }
    }
    return false;
}

}  // namespace engine::nav
