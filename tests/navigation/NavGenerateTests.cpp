// Generated nodes and connections (engine/navigation/NavGenerate.h, NavConnect.h) on analytic
// worlds: flat ground, hills, steep and gentle ramps, a bridge over the ground, a low ceiling,
// walls with a gap, a ledge that can be jumped down but not climbed, water, the surface filter,
// determinism and a regional rebuild.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

#include "navigation/NavConnect.h"
#include "navigation/NavGenerate.h"
#include "navigation/NavSearch.h"

using namespace engine;
using namespace engine::nav;
using Catch::Approx;

namespace {

// A world of surfaces y = f(x, z) over rectangles (solid `thickness` metres below the surface) and
// boxes. The capsule test is conservative in the same way the physics one is: the capsule is the
// vertical segment [feet + lift, feet + height] widened by its radius.
class TestWorld final : public SurfaceSource {
public:
    struct Slab {
        glm::vec2 min, max;
        std::function<float(float, float)> height;
        float thickness = 0.3f;
        std::uint64_t id = 1;
    };
    struct Box {
        glm::vec3 min, max;
    };
    std::vector<Slab> slabs;
    std::vector<Box> boxes;
    float water = -1.0e9f;
    std::uint64_t no_walk = 0;

    void flat(glm::vec2 min, glm::vec2 max, float y, std::uint64_t id = 1, float thickness = 0.3f) {
        slabs.push_back({min, max, [y](float, float) { return y; }, thickness, id});
    }

    std::uint32_t surfaces(float x, float z, float top, float bottom, std::span<SurfaceHit> out) const override {
        std::vector<SurfaceHit> hits;
        for (const Slab& s : slabs) {
            if (x < s.min.x || x > s.max.x || z < s.min.y || z > s.max.y) continue;
            const float y = s.height(x, z);
            if (y > top || y < bottom) continue;
            const float e = 0.01f;
            const float dx = (s.height(x + e, z) - s.height(x - e, z)) / (2 * e);
            const float dz = (s.height(x, z + e) - s.height(x, z - e)) / (2 * e);
            hits.push_back({{x, y, z}, glm::normalize(glm::vec3(-dx, 1, -dz)), s.id});
        }
        for (const Box& b : boxes) {  // a box's top is a surface too
            if (x < b.min.x || x > b.max.x || z < b.min.z || z > b.max.z || b.max.y > top || b.max.y < bottom) continue;
            hits.push_back({{x, b.max.y, z}, {0, 1, 0}, 99});
        }
        std::sort(hits.begin(), hits.end(), [](const SurfaceHit& a, const SurfaceHit& b) { return a.point.y > b.point.y; });
        const std::size_t n = std::min(hits.size(), out.size());
        std::copy_n(hits.begin(), n, out.begin());
        return static_cast<std::uint32_t>(n);
    }

    bool column_blocked(const glm::vec3& p, float r, float height, float lift) const {
        const float y0 = p.y + lift, y1 = p.y + height;
        for (const Box& b : boxes) {
            if (p.x + r < b.min.x || p.x - r > b.max.x || p.z + r < b.min.z || p.z - r > b.max.z) continue;
            if (y1 > b.min.y && y0 < b.max.y) return true;
        }
        for (const Slab& s : slabs) {
            if (p.x + r < s.min.x || p.x - r > s.max.x || p.z + r < s.min.y || p.z - r > s.max.y) continue;
            // Highest point of the slab under the capsule's footprint (centre and the edges).
            float top = -1.0e9f, low = 1.0e9f;
            for (glm::vec2 o : {glm::vec2(0, 0), glm::vec2(r, 0), glm::vec2(-r, 0), glm::vec2(0, r), glm::vec2(0, -r)}) {
                const float qx = std::clamp(p.x + o.x, s.min.x, s.max.x), qz = std::clamp(p.z + o.y, s.min.y, s.max.y);
                top = std::max(top, s.height(qx, qz));
                low = std::min(low, s.height(qx, qz));
            }
            if (y1 > low - s.thickness && y0 < top) return true;
        }
        return false;
    }

    bool blocked(const glm::vec3& a, const glm::vec3& b, float r, float h, float lift) const override {
        const int n = std::max(1, static_cast<int>(std::ceil(glm::distance(a, b) / 0.1f)));
        for (int i = 0; i <= n; ++i) {
            if (column_blocked(glm::mix(a, b, static_cast<float>(i) / static_cast<float>(n)), r, h, lift)) return true;
        }
        return false;
    }

    bool water_height(float, float, float& h) const override {
        if (water < -1.0e8f) return false;
        h = water;
        return true;
    }
    bool walkable(std::uint64_t s) const override { return s != no_walk || no_walk == 0; }
};

NavigationDesc desc_for(glm::vec3 center, glm::vec3 size) {
    NavigationDesc d;
    d.bounds_center = center;
    d.bounds_size = size;
    d.spacing = 1.0f;
    d.jitter = 0.0f;
    d.min_distance = 0.5f;
    d.agent_radius = 0.3f;
    d.agent_height = 1.8f;
    d.max_slope = 45.0f;
    d.max_step = 0.4f;
    d.max_drop = 1.0f;
    return d;
}

struct Built {
    NavGraph graph;
    NavSpatialIndex index;
    std::size_t rejected = 0;
    std::vector<RejectedPair> rejected_pairs;
};

void build(const TestWorld& w, const NavigationDesc& d, Built& b) {
    b.index.reset(d.connect_radius_or_default());
    NodeGenerator nodes;
    nodes.begin(d);
    REQUIRE(nodes.run(w, b.graph, b.index, 0));
    ConnectionGenerator edges;
    edges.begin(d);
    REQUIRE(edges.run(w, b.graph, b.index, 0));
    b.rejected = edges.rejected_total();
    b.rejected_pairs.assign(edges.rejected().begin(), edges.rejected().end());
}

NodeId at(const Built& b, glm::vec3 p) {
    return b.index.nearest(p, 1.0f, b.graph.nodes(), [](NodeId) { return true; });
}

}  // namespace

TEST_CASE("Flat ground: a regular grid, two-way edges whose cost is their length", "[navigation][generate]") {
    TestWorld w;
    w.flat({0, 0}, {10, 10}, 0.0f);
    Built b;
    build(w, desc_for({5, 0, 5}, {10, 4, 10}), b);
    REQUIRE(b.graph.node_count() == 100);
    for (const NavNode& n : b.graph.nodes()) REQUIRE(n.position.y == 0.0f);
    // Interior nodes have 8 neighbours (1 m and 1.41 m away, radius 1.75 m).
    const NodeId mid = at(b, {5.5f, 0, 5.5f});
    REQUIRE(b.graph.edges(mid).size() == 8);
    for (std::uint32_t i = 0; i < b.graph.capacity(); ++i) {
        for (const NavEdge& e : b.graph.edges(NodeId{i})) {
            REQUIRE((e.flags & kEdgePaired) != 0);
            REQUIRE(e.cost == Approx(e.distance).margin(1e-4f));
            REQUIRE(e.kind == EdgeKind::Walk);
        }
    }
}

TEST_CASE("Hills: nodes follow the height, uphill costs more than downhill", "[navigation][generate]") {
    TestWorld w;
    w.slabs.push_back({{0, 0}, {20, 6}, [](float x, float) { return 2.0f * std::sin(x * 0.3f); }, 0.3f, 1});
    Built b;
    NavigationDesc d = desc_for({10, 0, 3}, {20, 8, 6});
    build(w, d, b);
    REQUIRE(b.graph.node_count() > 100);
    for (const NavNode& n : b.graph.nodes()) REQUIRE(n.position.y == Approx(2.0f * std::sin(n.position.x * 0.3f)).margin(1e-4f));
    const NodeId lo = at(b, {0.5f, 0.0f, 2.5f}), hi = at(b, {4.5f, 2.0f, 2.5f});
    SearchScratch s;
    PathResult up, down;
    REQUIRE(find_path(b.graph, lo, hi, NavProfile::any(), s, up));
    REQUIRE(find_path(b.graph, hi, lo, NavProfile::any(), s, down));
    REQUIRE(up.cost > down.cost * 1.2f);
}

TEST_CASE("Slopes: too steep gives no nodes; profiles filter what was generated", "[navigation][generate]") {
    TestWorld w;
    w.flat({0, 0}, {6, 6}, 0.0f);
    // A 30 degree ramp from x = 6 to 12, then a plateau.
    const float t30 = std::tan(glm::radians(30.0f));
    w.slabs.push_back({{6, 0}, {12, 6}, [t30](float x, float) { return (x - 6.0f) * t30; }, 0.3f, 1});
    w.flat({12, 0}, {18, 6}, 6.0f * t30);
    // A 60 degree wall-like ramp elsewhere.
    const float t60 = std::tan(glm::radians(60.0f));
    w.slabs.push_back({{0, 10}, {4, 14}, [t60](float x, float) { return x * t60; }, 0.3f, 1});
    Built b;
    build(w, desc_for({9, 3, 7}, {18, 20, 14}), b);
    for (const NavNode& n : b.graph.nodes()) {
        REQUIRE(n.slope <= glm::radians(45.0f) + 1e-3f);
        REQUIRE_FALSE((n.position.z > 10.0f && n.position.x > 0.2f && n.position.x < 3.8f));  // none on the 60 degree ramp
    }
    const NodeId start = at(b, {1.5f, 0, 2.5f}), top = at(b, {16.5f, 6.0f * t30, 2.5f});
    REQUIRE(start.valid());
    REQUIRE(top.valid());
    SearchScratch s;
    PathResult p;
    NavProfile gentle;
    gentle.max_slope_radians = glm::radians(20.0f);
    REQUIRE_FALSE(find_path(b.graph, start, top, gentle, s, p));
    NavProfile normal;
    normal.max_slope_radians = glm::radians(35.0f);
    REQUIRE(find_path(b.graph, start, top, normal, s, p));
}

TEST_CASE("A bridge over the ground: two levels at one x, z, never connected to each other", "[navigation][generate]") {
    TestWorld w;
    w.flat({0, 0}, {20, 20}, 0.0f);
    w.flat({4, 8}, {16, 12}, 3.0f, 2);  // the deck, 2.7..3.0 m: clearance under it
    // Ramps up to the deck at both ends (from x = -4 to 4 and 16 to 24 would leave the region: use
    // waypoints in the scene; here the deck is checked on its own).
    Built b;
    build(w, desc_for({10, 2, 10}, {20, 6, 20}), b);
    const NodeId under = at(b, {10.5f, 0, 10.5f}), over = at(b, {10.5f, 3, 10.5f});
    REQUIRE(under.valid());
    REQUIRE(over.valid());
    REQUIRE(under != over);
    REQUIRE(b.graph.node(under).position.y == 0.0f);
    REQUIRE(b.graph.node(over).position.y == 3.0f);
    for (std::uint32_t i = 0; i < b.graph.capacity(); ++i) {
        const float y = b.graph.node(NodeId{i}).position.y;
        for (const NavEdge& e : b.graph.edges(NodeId{i})) REQUIRE(b.graph.node(e.to).position.y == y);
    }
    SearchScratch s;
    PathResult p;
    REQUIRE_FALSE(find_path(b.graph, under, over, NavProfile::any(), s, p));
}

TEST_CASE("A low ceiling (a cave too low for the agent) has no nodes under it", "[navigation][generate]") {
    TestWorld w;
    w.flat({0, 0}, {10, 10}, 0.0f);
    w.flat({3, 3}, {7, 7}, 1.6f, 2, 0.2f);  // a slab 1.4..1.6 m up: lower than the agent's 1.8 m
    Built b;
    build(w, desc_for({5, 1, 5}, {10, 4, 10}), b);
    for (const NavNode& n : b.graph.nodes()) {
        const bool under = n.position.x > 3.0f && n.position.x < 7.0f && n.position.z > 3.0f && n.position.z < 7.0f;
        if (under) REQUIRE(n.position.y > 1.0f);  // only on top of the slab
    }
}

TEST_CASE("Walls block connections; a route goes through the gap", "[navigation][generate]") {
    TestWorld w;
    w.flat({0, 0}, {12, 12}, 0.0f);
    w.boxes.push_back({{5.9f, 0, 0}, {6.1f, 2.5f, 8}});  // a wall along z with a gap from z = 8 to 12
    Built b;
    build(w, desc_for({6, 1, 6}, {12, 4, 12}), b);
    for (std::uint32_t i = 0; i < b.graph.capacity(); ++i) {
        const glm::vec3 a = b.graph.node(NodeId{i}).position;
        for (const NavEdge& e : b.graph.edges(NodeId{i})) {
            const glm::vec3 c = b.graph.node(e.to).position;
            const bool crosses = (a.x < 6.0f) != (c.x < 6.0f);
            if (crosses) REQUIRE(std::min(a.z, c.z) > 7.6f);  // only through the gap
        }
    }
    REQUIRE(std::any_of(b.rejected_pairs.begin(), b.rejected_pairs.end(),
                        [](const RejectedPair& r) { return r.reason == RejectReason::Obstacle; }));
    const NodeId a = at(b, {2.5f, 0, 2.5f}), c = at(b, {9.5f, 0, 2.5f});
    SearchScratch s;
    PathResult p;
    REQUIRE(find_path(b.graph, a, c, NavProfile::any(), s, p));
    REQUIRE(p.cost > 14.0f);  // around the wall's end, not 7 m straight
}

TEST_CASE("A ledge one may jump down but not climb gives one-way edges", "[navigation][generate]") {
    TestWorld w;
    w.flat({0, 0}, {6, 6}, 0.8f);  // a platform 0.8 m high (above max_step 0.4, within max_drop 1.0)
    w.flat({6, 0}, {12, 6}, 0.0f);
    Built b;
    build(w, desc_for({6, 1, 3}, {12, 4, 6}), b);
    const NodeId top = at(b, {2.5f, 0.8f, 2.5f}), bottom = at(b, {9.5f, 0, 2.5f});
    SearchScratch s;
    PathResult p;
    REQUIRE(find_path(b.graph, top, bottom, NavProfile::any(), s, p));
    REQUIRE_FALSE(find_path(b.graph, bottom, top, NavProfile::any(), s, p));
    bool one_way = false;
    for (std::uint32_t i = 0; i < b.graph.capacity(); ++i) {
        for (const NavEdge& e : b.graph.edges(NodeId{i})) {
            if ((e.flags & kEdgePaired) == 0) {
                one_way = true;
                REQUIRE(b.graph.node(NodeId{i}).position.y > b.graph.node(e.to).position.y);  // always downwards
            }
        }
    }
    REQUIRE(one_way);

    // Higher than max_drop: no edge at all.
    TestWorld cliff;
    cliff.flat({0, 0}, {6, 6}, 2.0f);
    cliff.flat({6, 0}, {12, 6}, 0.0f);
    Built c;
    build(cliff, desc_for({6, 1, 3}, {12, 6, 6}), c);
    REQUIRE_FALSE(find_path(c.graph, at(c, {2.5f, 2, 2.5f}), at(c, {9.5f, 0, 2.5f}), NavProfile::any(), s, p));
}

TEST_CASE("Deep water makes water nodes and swim edges", "[navigation][generate]") {
    TestWorld w;
    w.flat({0, 0}, {4, 4}, 1.0f);
    w.slabs.push_back({{4, 0}, {8, 4}, [](float x, float) { return 1.0f - std::sin((x - 4.0f) * 0.785398f); }, 0.3f, 1});
    w.flat({8, 0}, {12, 4}, 1.0f);
    w.water = 0.9f;  // the dip goes down to 0: deeper than wade_depth in the middle
    NavigationDesc d = desc_for({6, 0, 2}, {12, 6, 4});
    Built b;
    build(w, d, b);
    const NodeId mid = at(b, {6.5f, 0.1f, 1.5f});
    REQUIRE(mid.valid());
    REQUIRE((b.graph.node(mid).flags & kNodeWater) != 0);
    bool swim = false;
    for (const NavEdge& e : b.graph.edges(mid)) swim = swim || e.kind == EdgeKind::Swim;
    REQUIRE(swim);
    SearchScratch s;
    PathResult p;
    NavProfile walker;
    const NodeId left = at(b, {1.5f, 1, 1.5f}), right = at(b, {10.5f, 1, 1.5f});
    REQUIRE_FALSE(find_path(b.graph, left, right, walker, s, p));
    walker.swim = true;
    REQUIRE(find_path(b.graph, left, right, walker, s, p));
}

TEST_CASE("The surface filter keeps nodes off filtered surfaces", "[navigation][generate]") {
    TestWorld w;
    w.flat({0, 0}, {10, 10}, 0.0f, 1);
    w.flat({4, 4}, {6, 6}, 0.2f, 7);  // a low "roof" tile, walkable by slope, filtered by owner
    w.no_walk = 7;
    Built b;
    build(w, desc_for({5, 1, 5}, {10, 4, 10}), b);
    for (const NavNode& n : b.graph.nodes()) REQUIRE(n.position.y == 0.0f);
}

TEST_CASE("Generation is deterministic; a spread build gives the same graph", "[navigation][generate]") {
    TestWorld w;
    w.slabs.push_back({{0, 0}, {30, 30}, [](float x, float z) { return std::sin(x * 0.4f) + std::cos(z * 0.3f); }, 0.3f, 1});
    w.boxes.push_back({{10, -2, 10}, {12, 3, 20}});
    NavigationDesc d = desc_for({15, 0, 15}, {30, 8, 30});
    d.jitter = 0.3f;
    d.seed = 9;
    Built a, b;
    build(w, d, a);
    // The second one a few columns and nodes at a time.
    b.index.reset(d.connect_radius_or_default());
    NodeGenerator nodes;
    nodes.begin(d);
    while (!nodes.run(w, b.graph, b.index, 37)) {
    }
    ConnectionGenerator edges;
    edges.begin(d);
    while (!edges.run(w, b.graph, b.index, 11)) {
    }
    REQUIRE(a.graph.capacity() == b.graph.capacity());
    REQUIRE(a.graph.edge_count() == b.graph.edge_count());
    for (std::uint32_t i = 0; i < a.graph.capacity(); ++i) {
        REQUIRE(a.graph.node(NodeId{i}).position == b.graph.node(NodeId{i}).position);
        const auto ea = a.graph.edges(NodeId{i}), eb = b.graph.edges(NodeId{i});
        REQUIRE(ea.size() == eb.size());
        for (std::size_t k = 0; k < ea.size(); ++k) {
            REQUIRE(ea[k].to == eb[k].to);
            REQUIRE(ea[k].cost == eb[k].cost);
        }
    }
}

TEST_CASE("max_nodes cuts the generation short", "[navigation][generate]") {
    TestWorld w;
    w.flat({0, 0}, {20, 20}, 0.0f);
    NavigationDesc d = desc_for({10, 0, 10}, {20, 4, 20});
    d.max_nodes = 50;
    NavGraph g;
    NavSpatialIndex idx;
    idx.reset(2.0f);
    NodeGenerator nodes;
    nodes.begin(d);
    REQUIRE(nodes.run(w, g, idx, 0));
    REQUIRE(nodes.truncated());
    REQUIRE(g.node_count() == 50);
}

TEST_CASE("A regional generation only touches the columns of its disc", "[navigation][generate]") {
    TestWorld w;
    w.flat({0, 0}, {20, 20}, 0.0f);
    NavigationDesc d = desc_for({10, 0, 10}, {20, 4, 20});
    NavGraph g;
    NavSpatialIndex idx;
    idx.reset(d.connect_radius_or_default());
    NodeGenerator nodes;
    nodes.begin(d, {10, 0, 10}, 3.0f);
    REQUIRE(nodes.run(w, g, idx, 0));
    REQUIRE(g.node_count() > 20);
    REQUIRE(g.node_count() < 40);  // about pi x 3^2 = 28
    for (const NavNode& n : g.nodes()) REQUIRE(glm::distance(glm::vec2(n.position.x, n.position.z), glm::vec2(10, 10)) <= 3.0f);
}
