#include "navigation/NavConnect.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "navigation/NavGenerate.h"

namespace engine::nav {

void follow_ground(const SurfaceSource& source, const NavigationDesc& desc, const glm::vec3& a, const glm::vec3& b,
                   GroundProfile& out) {
    out.ok = false;
    out.reason = RejectReason::Ground;
    out.length = out.slope = out.rise = out.drop = out.climbed = out.descended = 0.0f;
    out.water = false;
    out.points.clear();
    const glm::vec2 a2(a.x, a.z), b2(b.x, b.z);
    const float dh = glm::distance(a2, b2);
    if (dh < 1e-3f) {
        out.reason = RejectReason::Distance;
        return;
    }
    const float piece = std::clamp(desc.spacing * 0.25f, 0.1f, 0.5f);
    const std::uint32_t n = std::max(1u, static_cast<std::uint32_t>(std::ceil(dh / piece)));
    const float ds = dh / static_cast<float>(n);
    const float max_slope = glm::radians(desc.max_slope);
    const float slope_rise = ds * std::tan(std::min(max_slope, glm::radians(89.0f)));
    std::array<SurfaceHit, 32> hits;
    float run_up = 0.0f, run_down = 0.0f;
    const auto close_run = [&] {
        out.rise = std::max(out.rise, run_up);
        out.drop = std::max(out.drop, run_down);
        run_up = run_down = 0.0f;
    };
    const auto wet = [&](const glm::vec3& p) {
        float h = 0.0f;
        return source.water_height(p.x, p.z, h) && h - p.y > desc.wade_depth;
    };
    out.water = wet(a) || wet(b);
    glm::vec3 prev = a;
    out.points.push_back(a);
    for (std::uint32_t k = 1; k <= n; ++k) {
        const glm::vec2 xz = glm::mix(a2, b2, static_cast<float>(k) / static_cast<float>(n));
        float y = b.y;
        if (k < n) {
            // The surface nearest the previous piece's height, within what a step or a walkable
            // slope can rise and what a drop can fall.
            const float top = prev.y + std::max(desc.max_step, slope_rise) + 0.05f;
            const float bottom = prev.y - std::max(desc.max_drop, slope_rise) - 0.05f;
            const std::uint32_t count = source.surfaces(xz.x, xz.y, top, bottom, hits);
            const SurfaceHit* best = nullptr;
            for (std::uint32_t i = 0; i < count; ++i) {
                if (best == nullptr || std::abs(hits[i].point.y - prev.y) < std::abs(best->point.y - prev.y)) {
                    best = &hits[i];
                }
            }
            if (best == nullptr) return;  // a gap: no ground within reach
            if (!source.walkable(best->surface)) {
                out.reason = RejectReason::Surface;
                return;
            }
            y = best->point.y;
        }
        const float dy = y - prev.y;
        if (std::atan2(std::abs(dy), ds) <= max_slope + 1e-4f) {
            close_run();
            out.slope = std::max(out.slope, std::atan2(std::abs(dy), ds));
            if (dy > 0.0f) {
                out.climbed += dy;
            } else {
                out.descended -= dy;
            }
        } else if (dy > 0.0f) {
            run_up += dy;  // a run steeper than max_slope is a step
        } else {
            run_down -= dy;
        }
        out.length += std::sqrt(ds * ds + dy * dy);
        const glm::vec3 p(xz.x, y, xz.y);
        if (k < n && !out.water) out.water = wet(p);
        out.points.push_back(p);
        prev = p;
    }
    close_run();
    out.ok = true;
}

namespace {

// The capsule's path along a ground profile: steep pieces become a vertical and a horizontal part
// (up then across when climbing, across then down when dropping), and runs where the ground stays
// under the chord are one straight sweep.
bool sweep_blocked(const SurfaceSource& source, const NavigationDesc& desc, const GroundProfile& g) {
    const float lift = agent_lift(desc);
    const float max_slope = glm::radians(desc.max_slope);
    std::array<glm::vec3, 160> q;
    std::size_t nq = 0;
    const auto add = [&](const glm::vec3& p) {
        if (nq < q.size()) q[nq++] = p;
    };
    const glm::vec3 a = g.points.front(), b = g.points.back();
    const glm::vec2 travel = glm::vec2(b.x - a.x, b.z - a.z);
    const float travel_len = glm::length(travel);
    const glm::vec2 dir = travel_len > 1e-5f ? travel / travel_len : glm::vec2(0.0f);
    add(a);
    for (std::size_t k = 1; k < g.points.size(); ++k) {
        const glm::vec3& p0 = g.points[k - 1];
        const glm::vec3& p1 = g.points[k];
        const float ds = glm::distance(glm::vec2(p0.x, p0.z), glm::vec2(p1.x, p1.z));
        if (std::atan2(std::abs(p1.y - p0.y), ds) > max_slope + 1e-4f) {
            if (p1.y > p0.y) {
                add(glm::vec3(p0.x, p1.y, p0.z));  // up, then across
            } else {
                // Across, then down a capsule radius past the edge (a unit falls clear of the ledge,
                // it does not slide down its face), then on.
                const float along = std::min(glm::dot(glm::vec2(p1.x - a.x, p1.z - a.z), dir) + desc.agent_radius,
                                             travel_len);
                const glm::vec2 past = glm::vec2(a.x, a.z) + dir * along;
                add(glm::vec3(past.x, p0.y, past.y));
                add(glm::vec3(past.x, p1.y, past.y));
                continue;
            }
        }
        add(p1);
    }
    if (nq < 2) return false;
    // Greedy: from an anchor, the farthest point such that no point in between rises above the
    // chord by more than half the lift.
    std::size_t s = 0;
    while (s + 1 < nq) {
        std::size_t e = s + 1;
        for (std::size_t cand = nq - 1; cand > s + 1; --cand) {
            bool ok = true;
            const glm::vec2 s2(q[s].x, q[s].z), e2(q[cand].x, q[cand].z);
            const float len = glm::distance(s2, e2);
            for (std::size_t k = s + 1; k < cand && ok; ++k) {
                const float t = len > 1e-5f ? glm::distance(s2, glm::vec2(q[k].x, q[k].z)) / len : 0.5f;
                const float chord = q[s].y + (q[cand].y - q[s].y) * std::clamp(t, 0.0f, 1.0f);
                ok = q[k].y <= chord + 0.5f * lift && len > 1e-5f;
            }
            if (ok) {
                e = cand;
                break;
            }
        }
        if (source.blocked(q[s], q[e], desc.agent_radius, desc.agent_height, lift)) return true;
        s = e;
    }
    return false;
}

}  // namespace

void ConnectionGenerator::begin(const NavigationDesc& desc, const glm::vec3& center, float radius) {
    desc_ = desc;
    region_center_ = glm::vec2(center.x, center.z);
    region_radius_ = radius;
    next_ = 0;
    done_ = false;
}

bool ConnectionGenerator::in_region(const glm::vec3& p) const {
    return region_radius_ <= 0.0f || glm::distance(glm::vec2(p.x, p.z), region_center_) <= region_radius_;
}

bool ConnectionGenerator::connect_pair(const SurfaceSource& source, NavGraph& graph, NodeId a, NodeId b,
                                       RejectReason* reason) {
    const auto reject = [&](RejectReason r) {
        ++rejected_total_;
        if (rejected_.size() < kMaxRejectedKept) rejected_.push_back({a, b, r});
        if (reason != nullptr) *reason = r;
        return false;
    };
    const NavNode& na = graph.node(a);
    const NavNode& nb = graph.node(b);
    if (glm::distance(na.position, nb.position) > desc_.connect_radius_or_default() + 1e-4f) {
        return reject(RejectReason::Distance);
    }
    // Follow the ground from the higher node down (a drop is found within the drop's reach), then
    // read the other direction from the same profile.
    const bool a_high = na.position.y >= nb.position.y;
    const NodeId hi = a_high ? a : b, lo = a_high ? b : a;
    follow_ground(source, desc_, graph.node(hi).position, graph.node(lo).position, profile_);
    if (!profile_.ok) return reject(profile_.reason);
    // Per direction: hi -> lo climbs `rise` and falls `drop`; lo -> hi the other way round.
    const bool down_ok = profile_.rise <= desc_.max_step + 1e-4f && profile_.drop <= desc_.max_drop + 1e-4f;
    const bool up_ok = profile_.drop <= desc_.max_step + 1e-4f && profile_.rise <= desc_.max_drop + 1e-4f;
    if (!down_ok && !up_ok) return reject(RejectReason::Limits);
    if (sweep_blocked(source, desc_, profile_)) return reject(RejectReason::Obstacle);

    const glm::vec3 ph = graph.node(hi).position, pl = graph.node(lo).position;
    const float run = std::max(glm::distance(glm::vec2(ph.x, ph.z), glm::vec2(pl.x, pl.z)), 1e-3f);
    const float base = profile_.length * (profile_.water ? 1.0f + desc_.water_cost : 1.0f);
    const auto cost = [&](float climbed, float descended) {
        return base * (1.0f + desc_.uphill_cost * climbed / run + desc_.downhill_cost * descended / run);
    };
    NavEdge e;
    e.distance = profile_.length;
    e.slope = profile_.slope;
    e.kind = profile_.water ? EdgeKind::Swim : EdgeKind::Walk;
    bool added = false;
    const auto add = [&](NodeId from, NodeId to, float c, float step) {
        if (const NavEdge* old = graph.find_edge(from, to); old != nullptr && (old->flags & kEdgeExplicit) != 0) return;
        e.to = to;
        e.cost = c;
        e.step = step;
        e.flags = 0;
        added = graph.add_edge(from, e) || added;
    };
    if (down_ok) add(hi, lo, cost(profile_.climbed, profile_.descended), profile_.rise);
    if (up_ok) add(lo, hi, cost(profile_.descended, profile_.climbed), profile_.drop);
    return added;
}

bool ConnectionGenerator::run(const SurfaceSource& source, NavGraph& graph, const NavSpatialIndex& index,
                              std::uint32_t nodes) {
    const float radius = desc_.connect_radius_or_default();
    std::uint32_t processed = 0;
    while (next_ < graph.capacity() && (nodes == 0 || processed < nodes)) {
        const NodeId a{next_++};
        if (!graph.valid(a) || (graph.node(a).flags & kNodeNoAuto) != 0) continue;
        const glm::vec3 pa = graph.node(a).position;
        if (!in_region(pa)) continue;
        ++processed;
        candidates_.clear();
        index.query(pa, radius, graph.nodes(), candidates_);
        for (NodeId b : candidates_) {
            if (b == a || !graph.valid(b) || (graph.node(b).flags & kNodeNoAuto) != 0) continue;
            if (b < a && in_region(graph.node(b).position)) continue;  // validated from b
            connect_pair(source, graph, a, b);
        }
    }
    done_ = next_ >= graph.capacity();
    return done_;
}

}  // namespace engine::nav
