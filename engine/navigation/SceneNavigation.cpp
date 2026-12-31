#include "navigation/SceneNavigation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iterator>

#include "core/Log.h"
#include "core/Time.h"
#include "navigation/NavFile.h"
#include "physics/ScenePhysics.h"
#include "scene/Scene.h"
#include "scene/SceneJson.h"

namespace engine {
namespace {

// The collision world as the generators see it (navigation/NavSurface.h).
class PhysicsSurfaces final : public nav::SurfaceSource {
public:
    PhysicsSurfaces(const Scene& scene, const ScenePhysics& physics, const nav::NavigationDesc& desc)
        : scene_(scene), physics_(physics), layers_(desc.layers), no_walk_(desc.no_walk_tags) {}

    std::uint32_t surfaces(float x, float z, float y_top, float y_bottom, std::span<nav::SurfaceHit> out) const override {
        if (!(y_top > y_bottom) || out.empty()) return 0;
        std::array<RayHit, 64> hits;
        const std::uint32_t n =
            physics_.raycast_all({x, y_top, z}, {0.0f, -1.0f, 0.0f}, y_top - y_bottom, layers_, hits);
        std::uint32_t count = 0;
        for (std::uint32_t i = 0; i < n && count < out.size(); ++i) {
            const RayHit& h = hits[i];
            // Undersides, walls and the inside of a solid the ray starts in are not ground.
            if (h.back_face || h.normal.y < 0.05f || h.distance < 1e-4f) continue;
            // A ray along an edge between two triangles hits both: one surface.
            if (count > 0 && std::abs(out[count - 1].point.y - h.point.y) < 1e-3f) continue;
            out[count++] = {h.point, h.normal, h.user_data};
        }
        return count;
    }

    bool blocked(const glm::vec3& a, const glm::vec3& b, float radius, float height, float lift) const override {
        ShapeDesc capsule;
        capsule.type = ShapeType::Capsule;
        capsule.radius = radius;
        capsule.half_height = std::max(0.0f, 0.5f * (height - lift) - radius);
        const glm::vec3 up(0.0f, lift + radius + capsule.half_height, 0.0f);
        QueryFilter filter;
        filter.layers = layers_;
        RayHit hit;
        const glm::vec3 d = b - a;
        const float len = glm::length(d);
        if (len < 1e-4f) {
            // Standing there: a tiny sweep reports what the capsule already overlaps (fraction 0).
            return physics_.world().shape_cast(capsule, a + up - glm::vec3(0.0f, 0.005f, 0.0f), glm::quat(1, 0, 0, 0),
                                               {0.0f, 1.0f, 0.0f}, 0.01f, hit, filter);
        }
        return physics_.world().shape_cast(capsule, a + up, glm::quat(1, 0, 0, 0), d, len, hit, filter);
    }

    bool water_height(float x, float z, float& height) const override {
        if (!physics_.has_water()) return false;
        const WaterSample s = physics_.water()(x, z);
        if (s.height < -1.0e5f) return false;
        height = s.height;
        return true;
    }

    bool walkable(std::uint64_t surface) const override {
        if (no_walk_.empty()) return true;
        const auto e = static_cast<entt::entity>(static_cast<std::uint32_t>(surface));
        if (!scene_.valid(e)) return true;
        const Tags* tags = scene_.registry().try_get<Tags>(e);
        if (tags == nullptr) return true;
        for (const std::string& t : tags->values) {
            if (std::find(no_walk_.begin(), no_walk_.end(), t) != no_walk_.end()) return false;
        }
        return true;
    }

private:
    const Scene& scene_;
    const ScenePhysics& physics_;
    std::uint8_t layers_;
    std::vector<std::string> no_walk_;
};

// FNV-1a over bytes, then mixed: the cache signature.
struct Hasher {
    std::uint64_t h = 0xCBF29CE484222325ull;
    void bytes(const void* p, std::size_t n) {
        const auto* b = static_cast<const unsigned char*>(p);
        for (std::size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 0x100000001B3ull;
    }
    void text(std::string_view s) {
        bytes(s.data(), s.size());
        bytes("\0", 1);
    }
    template <typename T>
    void value(const T& v) {
        bytes(&v, sizeof(T));
    }
};

std::uint32_t entity_key(entt::entity e) { return static_cast<std::uint32_t>(entt::to_integral(e)); }

}  // namespace

SceneNavigation::SceneNavigation() = default;
SceneNavigation::~SceneNavigation() = default;

void SceneNavigation::start(Scene& scene, ScenePhysics* physics, const std::filesystem::path& cache,
                            std::function<std::uint64_t()> world_signature) {
    stop();
    scene_ = &scene;
    physics_ = physics;
    cache_ = cache;
    world_signature_ = std::move(world_signature);
    // The first `navigation` component in file order.
    std::uint64_t best = ~0ull;
    for (auto [e, n, id] : scene.registry().view<const Navigation, const EntityId>().each()) {
        (void)e;
        if (id.order < best) {
            best = id.order;
            desc_ = n.desc;
            active_ = true;
        }
    }
    if (!active_) return;
    if (physics_ != nullptr) surfaces_ = std::make_unique<PhysicsSurfaces>(scene, *physics_, desc_);
    begin_build();
    if (desc_.build_steps == 0) run_build(0);
}

void SceneNavigation::stop() {
    active_ = false;
    phase_ = Phase::Idle;
    graph_.clear();
    index_.clear();
    surfaces_.reset();
    waypoints_.clear();
    last_path_.clear();
    last_area_.clear();
    connect_gen_.clear_rejected();
    stats_ = {};
    label_.clear();
    scene_ = nullptr;
    physics_ = nullptr;
    world_signature_ = {};
}

void SceneNavigation::begin_build() {
    graph_.clear();
    index_.reset(std::max(desc_.connect_radius_or_default(), 0.25f));
    waypoints_.clear();
    last_path_.clear();
    last_area_.clear();
    connect_gen_.clear_rejected();
    connect_gen_.begin(desc_);
    stats_ = {};
    build_start_ns_ = Clock::now_ns();
    build_ms_ = 0.0;
    signature_ = 0;
    const bool generated = surfaces_ != nullptr && desc_.generate;
    if (generated && desc_.cache && !cache_.empty()) {
        signature_ = compute_signature();
        if (load_cache()) {
            stats_.from_cache = true;
            phase_ = Phase::Done;
            finish_build();
            return;
        }
    }
    nodes_gen_.begin(desc_);
    phase_ = generated ? Phase::Nodes : Phase::Waypoints;
}

void SceneNavigation::run_build(std::uint32_t budget) {
    const std::int64_t t0 = Clock::now_ns();
    const auto spent = [&] { build_ms_ += static_cast<double>(Clock::now_ns() - t0) / 1.0e6; };
    ++stats_.build_frames;
    while (phase_ != Phase::Done && phase_ != Phase::Idle) {
        switch (phase_) {
            case Phase::Nodes:
                if (!nodes_gen_.run(*surfaces_, graph_, index_, budget)) {
                    spent();
                    return;  // more columns next frame
                }
                phase_ = Phase::Waypoints;
                break;
            case Phase::Waypoints:
                add_scene_waypoints();
                phase_ = Phase::Connect;
                connect_gen_.begin(desc_);
                break;
            case Phase::Connect:
                if (surfaces_ != nullptr && !connect_gen_.run(*surfaces_, graph_, index_, budget)) {
                    spent();
                    return;
                }
                phase_ = Phase::Links;
                break;
            case Phase::Links:
                add_scene_links();
                phase_ = Phase::Done;
                spent();
                finish_build();
                if (signature_ != 0) save_cache();
                return;
            default: return;
        }
        if (budget != 0) {  // a spread build moves on to the next phase next frame
            spent();
            return;
        }
    }
    spent();
}

void SceneNavigation::finish_build() {
    stats_.truncated = stats_.truncated || nodes_gen_.truncated();
    stats_.rejected = std::max<std::size_t>(stats_.rejected, connect_gen_.rejected_total());
    stats_.build_ms = stats_.from_cache ? static_cast<double>(Clock::now_ns() - build_start_ns_) / 1.0e6 : build_ms_;
    stats_.nodes = graph_.node_count();
    stats_.edges = graph_.edge_count();
    stats_.waypoints = waypoints_.size();
    stats_.generated = stats_.nodes - std::min(stats_.nodes, stats_.waypoints);
    if (stats_.truncated) {
        ENGINE_LOG_ERROR("Navigation: the graph reached max_nodes ({}) and was cut short; raise \"max_nodes\" or "
                         "\"spacing\", or make \"bounds\" smaller",
                         desc_.max_nodes);
    }
    ENGINE_LOG_INFO("Navigation graph: {} nodes ({} waypoints), {} edges, {} pairs rejected, {:.1f} ms{}",
                    stats_.nodes, stats_.waypoints, stats_.edges, stats_.rejected, stats_.build_ms,
                    stats_.from_cache ? " (from the cache)" : "");
}

void SceneNavigation::update() {
    if (!active_ || phase_ == Phase::Done || phase_ == Phase::Idle) return;
    run_build(std::max<std::uint32_t>(desc_.build_steps, 1));
}

glm::vec3 SceneNavigation::world_position(entt::entity e) const {
    glm::mat4 m(1.0f);
    for (entt::entity at = e; at != entt::null; at = scene_->parent(at)) {
        m = scene_->registry().get<const Transform>(at).local_matrix() * m;
    }
    return glm::vec3(m[3]);
}

void SceneNavigation::add_waypoint_entity(entt::entity e) {
    const NavWaypoint* w = scene_->registry().try_get<NavWaypoint>(e);
    if (w == nullptr || waypoints_.contains(entity_key(e))) return;
    nav::NavNode n;
    n.position = world_position(e);
    n.kind = w->kind;
    n.flags = w->auto_connect ? 0 : nav::kNodeNoAuto;
    n.user = entity_key(e) + 1;
    const nav::NodeId id = graph_.add_node(n);
    if (!id.valid()) return;
    index_.insert(id, n.position);
    waypoints_[entity_key(e)] = id;
}

void SceneNavigation::add_scene_waypoints() {
    // In file order, so ids are the same every time.
    std::vector<std::pair<std::uint64_t, entt::entity>> order;
    for (auto [e, w, id] : scene_->registry().view<const NavWaypoint, const EntityId>().each()) {
        (void)w;
        order.emplace_back(id.order, e);
    }
    std::sort(order.begin(), order.end());
    for (const auto& [o, e] : order) add_waypoint_entity(e);
}

void SceneNavigation::add_links_of(entt::entity e) {
    const NavLink* l = scene_->registry().try_get<NavLink>(e);
    if (l == nullptr) return;
    const std::string& from_id = scene_->id_of(e);
    const nav::NodeId from = waypoint_of(e);
    if (!from.valid()) {
        ENGINE_LOG_ERROR("Navigation: entity \"{}\" has nav_link but no nav_waypoint; its links are ignored", from_id);
        return;
    }
    for (const nav::LinkDesc& d : l->links) {
        const entt::entity other = scene_->find(d.to);
        const nav::NodeId to = other != entt::null ? waypoint_of(other) : nav::NodeId{};
        if (!to.valid()) {
            ENGINE_LOG_ERROR("Navigation: entity \"{}\": nav_link.to \"{}\" is not an entity with a nav_waypoint; link "
                             "ignored",
                             from_id, d.to);
            continue;
        }
        nav::EdgeDesc ed;
        ed.kind = d.kind;
        ed.cost = d.cost;
        ed.cost_back = d.cost_back;
        link(from, to, ed, d.bidirectional);
    }
}

void SceneNavigation::add_scene_links() {
    std::vector<std::pair<std::uint64_t, entt::entity>> order;
    for (auto [e, l, id] : scene_->registry().view<const NavLink, const EntityId>().each()) {
        (void)l;
        order.emplace_back(id.order, e);
    }
    std::sort(order.begin(), order.end());
    for (const auto& [o, e] : order) add_links_of(e);
}

const nav::NavProfile* SceneNavigation::profile(std::string_view name) const {
    for (const nav::NamedProfile& p : desc_.profiles) {
        if (p.name == name) return &p.profile;
    }
    return nullptr;
}

nav::NodeId SceneNavigation::nearest(const glm::vec3& position, float max_distance) const {
    return index_.nearest(position, max_distance, graph_.nodes(), [&](nav::NodeId id) { return graph_.valid(id); });
}

bool SceneNavigation::find_path(nav::NodeId from, nav::NodeId to, const nav::NavProfile& profile, nav::PathResult& out) {
    const bool ok = nav::find_path(graph_, from, to, profile, scratch_, out);
    last_path_ = out;
    return ok;
}

void SceneNavigation::reachable(nav::NodeId from, float budget, const nav::NavProfile& profile,
                                nav::ReachableResult& out) {
    nav::reachable(graph_, from, budget, profile, scratch_, out);
    last_area_ = out;
}

bool SceneNavigation::path_in_area(nav::NodeId target, nav::PathResult& out) const {
    return nav::reachable_path(last_area_, target, out);
}

nav::NodeId SceneNavigation::add_waypoint(const glm::vec3& position, nav::NodeKind kind, bool auto_connect) {
    if (!active_) return {};
    nav::NavNode n;
    n.position = position;
    n.kind = kind;
    n.flags = auto_connect ? 0 : nav::kNodeNoAuto;
    const nav::NodeId id = graph_.add_node(n);
    if (!id.valid()) return id;
    index_.insert(id, position);
    if (auto_connect && surfaces_ != nullptr) {
        near_.clear();
        index_.query(position, desc_.connect_radius_or_default(), graph_.nodes(), near_);
        for (nav::NodeId other : near_) {
            if (other == id || (graph_.node(other).flags & nav::kNodeNoAuto) != 0) continue;
            connect_gen_.connect_pair(*surfaces_, graph_, id, other);
        }
    }
    stats_.nodes = graph_.node_count();
    stats_.edges = graph_.edge_count();
    return id;
}

bool SceneNavigation::link(nav::NodeId a, nav::NodeId b, const nav::EdgeDesc& desc, bool bidirectional) {
    nav::EdgeDesc d = desc;
    d.flags = static_cast<std::uint8_t>(d.flags | nav::kEdgeExplicit);
    const bool ok = graph_.connect(a, b, d, bidirectional);
    stats_.edges = graph_.edge_count();
    return ok;
}

bool SceneNavigation::unlink(nav::NodeId a, nav::NodeId b) {
    const bool ab = graph_.remove_edge(a, b);
    const bool ba = graph_.remove_edge(b, a);
    stats_.edges = graph_.edge_count();
    return ab || ba;
}

void SceneNavigation::set_blocked(nav::NodeId id, bool blocked) { graph_.set_flag(id, nav::kNodeBlocked, blocked); }

nav::NodeId SceneNavigation::waypoint_of(entt::entity e) const {
    const auto it = waypoints_.find(entity_key(e));
    return it != waypoints_.end() ? it->second : nav::NodeId{};
}

void SceneNavigation::add_entity(entt::entity e) {
    if (!active_ || scene_ == nullptr || !scene_->registry().all_of<NavWaypoint>(e)) return;
    const NavWaypoint& w = scene_->registry().get<const NavWaypoint>(e);
    const nav::NodeId id = add_waypoint(world_position(e), w.kind, w.auto_connect);
    if (!id.valid()) return;
    waypoints_[entity_key(e)] = id;
    add_links_of(e);
    stats_.waypoints = waypoints_.size();
}

void SceneNavigation::remove_entity(entt::entity e) {
    const auto it = waypoints_.find(entity_key(e));
    if (it == waypoints_.end()) return;
    const nav::NodeId id = it->second;
    if (graph_.valid(id)) {
        index_.remove(id, graph_.node(id).position);
        graph_.remove_node(id);
    }
    waypoints_.erase(it);
    stats_.waypoints = waypoints_.size();
    stats_.nodes = graph_.node_count();
    stats_.edges = graph_.edge_count();
}

void SceneNavigation::rebuild(const glm::vec3& center, float radius) {
    if (!active_ || surfaces_ == nullptr || !desc_.generate || phase_ != Phase::Done) return;
    const std::int64_t t0 = Clock::now_ns();
    glm::vec3 c = center;
    float r = radius;
    if (r <= 0.0f) {  // the whole region: every generated node again, waypoints and links stay
        c = desc_.bounds_center;
        r = 0.5f * glm::length(glm::vec2(desc_.bounds_size.x, desc_.bounds_size.z)) + desc_.spacing;
    }
    const glm::vec2 c2(c.x, c.z);
    const float reach = desc_.connect_radius_or_default();
    // 1. The generated nodes of the disc go.
    std::vector<nav::NodeId> gone;
    for (std::uint32_t i = 0; i < graph_.capacity(); ++i) {
        const nav::NodeId id{i};
        if (!graph_.valid(id)) continue;
        const nav::NavNode& n = graph_.node(id);
        if (n.kind == nav::NodeKind::Generated && glm::distance(glm::vec2(n.position.x, n.position.z), c2) <= r) {
            index_.remove(id, n.position);
            gone.push_back(id);
        }
    }
    graph_.remove_nodes(gone);
    // 2. New nodes in the disc.
    nodes_gen_.begin(desc_, c, r);
    nodes_gen_.run(*surfaces_, graph_, index_, 0);
    // 3. Generated edges of every node the new connections may touch go, both ways.
    const float outer = r + reach;
    for (std::uint32_t i = 0; i < graph_.capacity(); ++i) {
        const nav::NodeId id{i};
        if (!graph_.valid(id)) continue;
        const glm::vec3 p = graph_.node(id).position;
        if (glm::distance(glm::vec2(p.x, p.z), c2) > outer) continue;
        graph_.keep_edges_if(id, [](nav::NodeId, const nav::NavEdge& e) { return (e.flags & nav::kEdgeExplicit) != 0; });
        near_.clear();
        index_.query(p, reach, graph_.nodes(), near_);
        for (nav::NodeId other : near_) {
            const nav::NavEdge* back = graph_.find_edge(other, id);
            if (back != nullptr && (back->flags & nav::kEdgeExplicit) == 0) graph_.remove_edge(other, id);
        }
    }
    // 4. Connections again for those nodes.
    connect_gen_.begin(desc_, c, outer);
    connect_gen_.run(*surfaces_, graph_, index_, 0);
    stats_.nodes = graph_.node_count();
    stats_.edges = graph_.edge_count();
    stats_.generated = stats_.nodes - std::min(stats_.nodes, waypoints_.size());
    stats_.truncated = stats_.truncated || nodes_gen_.truncated();
    last_path_.clear();
    last_area_.clear();
    ENGINE_LOG_INFO("Navigation: rebuilt {:.0f} m around ({:.1f}, {:.1f}) in {:.1f} ms: {} nodes, {} edges", r, c.x, c.z,
                    static_cast<double>(Clock::now_ns() - t0) / 1.0e6, stats_.nodes, stats_.edges);
}

// ---- Cache --------------------------------------------------------------------------------------

std::uint64_t SceneNavigation::compute_signature() const {
    Hasher h;
    h.value(nav::kNavFileVersion);
    // Every entity that can change the collision world or the graph, as the scene file says it.
    std::vector<std::pair<std::uint64_t, entt::entity>> order;
    const auto& reg = scene_->registry();
    for (auto [e, id] : reg.view<const EntityId>().each()) {
        if (reg.any_of<Navigation, NavWaypoint, NavLink, Collider, Terrain, Vegetation, Foliage, Destructible>(e)) {
            order.emplace_back(id.order, e);
        }
    }
    std::sort(order.begin(), order.end());
    for (const auto& [o, e] : order) {
        h.text(scene_->id_of(e));
        h.text(scene_json::write_entity(*scene_, e).dump());
        const glm::vec3 p = world_position(e);  // a parent's transform moves it too
        h.value(p);
    }
    if (world_signature_) h.value(world_signature_());
    return h.h == 0 ? 1 : h.h;
}

bool SceneNavigation::load_cache() {
    nav::NavFileInfo info;
    std::string error;
    if (!nav::read_graph(cache_, signature_, graph_, info, error)) {
        ENGINE_LOG_INFO("Navigation: generating the graph ({}: {})", cache_.filename().string(), error);
        graph_.clear();
        return false;
    }
    index_.reset(std::max(desc_.connect_radius_or_default(), 0.25f));
    for (std::uint32_t i = 0; i < graph_.capacity(); ++i) {
        if (graph_.valid(nav::NodeId{i})) index_.insert(nav::NodeId{i}, graph_.node(nav::NodeId{i}).position);
    }
    for (const auto& [id, node] : info.waypoints) {
        const entt::entity e = scene_->find(id);
        if (e != entt::null) waypoints_[entity_key(e)] = node;
    }
    stats_.truncated = info.truncated;
    stats_.rejected = static_cast<std::size_t>(info.rejected);
    return true;
}

void SceneNavigation::save_cache() const {
    nav::NavFileInfo info;
    info.signature = signature_;
    info.truncated = stats_.truncated;
    info.rejected = stats_.rejected;
    for (const auto& [key, node] : waypoints_) {
        const auto e = static_cast<entt::entity>(key);
        if (scene_->valid(e)) info.waypoints.emplace_back(scene_->id_of(e), node);
    }
    std::sort(info.waypoints.begin(), info.waypoints.end());
    std::string error;
    if (!nav::write_graph(cache_, graph_, info, error)) {
        ENGINE_LOG_WARN("Navigation: the graph was not cached: {}", error);
    }
}

// ---- Navigation view ----------------------------------------------------------------------------

namespace {

namespace colors {
constexpr std::uint32_t kNode = debug_color(90, 200, 255);
constexpr std::uint32_t kWaterNode = debug_color(40, 120, 255);
constexpr std::uint32_t kBlocked = debug_color(255, 50, 50);
constexpr std::uint32_t kWaypoint = debug_color(255, 230, 60);
constexpr std::uint32_t kSpecial = debug_color(255, 140, 30);
constexpr std::uint32_t kEdge = debug_color(170, 235, 170, 170);
constexpr std::uint32_t kOneWay = debug_color(255, 160, 60);
constexpr std::uint32_t kSwim = debug_color(60, 170, 255, 200);
constexpr std::uint32_t kExplicit = debug_color(255, 230, 60, 220);
constexpr std::uint32_t kPath = debug_color(255, 255, 255);
constexpr std::array<std::uint32_t, nav::kRejectReasonCount> kRejected = {
    debug_color(90, 90, 90, 120),    // distance
    debug_color(150, 110, 70, 150),  // ground
    debug_color(200, 120, 60, 150),  // surface
    debug_color(220, 60, 220, 150),  // limits
    debug_color(255, 60, 60, 150),   // obstacle
};
}  // namespace colors

std::uint32_t cost_color(float t) {  // green (cheap) to red (the budget)
    t = std::clamp(t, 0.0f, 1.0f);
    return debug_color(static_cast<std::uint8_t>(40 + 215 * t), static_cast<std::uint8_t>(230 - 180 * t), 60);
}

}  // namespace

void SceneNavigation::collect_debug_lines(DebugLineList& out, const glm::vec3& eye, float radius) {
    const std::uint32_t first = out.size();
    if (!active_) return;
    const glm::vec3 up(0.0f, 0.08f, 0.0f);  // over the ground, so the lines are not buried in it
    near_.clear();
    index_.query(eye, radius, graph_.nodes(), near_);
    const auto cross = [&](const glm::vec3& p, float s, std::uint32_t c) {
        out.add(p + up + glm::vec3(-s, 0, 0), p + up + glm::vec3(s, 0, 0), c);
        out.add(p + up + glm::vec3(0, 0, -s), p + up + glm::vec3(0, 0, s), c);
    };
    // Routes and areas first: they matter most when the line budget runs out.
    if ((debug_mask_ & nav_debug::kPath) != 0 && last_path_.found) {
        for (std::size_t i = 1; i < last_path_.nodes.size(); ++i) {
            if (!graph_.valid(last_path_.nodes[i - 1]) || !graph_.valid(last_path_.nodes[i])) continue;
            const glm::vec3 a = graph_.node(last_path_.nodes[i - 1]).position + 2.0f * up;
            const glm::vec3 b = graph_.node(last_path_.nodes[i]).position + 2.0f * up;
            out.add(a, b, colors::kPath);
            out.add(a + up, b + up, colors::kPath);
        }
    }
    if ((debug_mask_ & nav_debug::kArea) != 0 && !last_area_.nodes.empty()) {
        const float budget = last_area_.budget > 0.0f ? last_area_.budget : 1.0f;
        for (const nav::ReachableNode& r : last_area_.nodes) {
            if (!graph_.valid(r.node)) continue;
            const glm::vec3 p = graph_.node(r.node).position;
            if (glm::distance(p, eye) > radius) continue;
            out.add(p + up, p + up + glm::vec3(0.0f, 0.5f, 0.0f), cost_color(r.cost / budget));
        }
    }
    if ((debug_mask_ & nav_debug::kRejected) != 0) {
        for (const nav::RejectedPair& r : connect_gen_.rejected()) {
            if (!graph_.valid(r.a) || !graph_.valid(r.b)) continue;
            const glm::vec3 a = graph_.node(r.a).position, b = graph_.node(r.b).position;
            if (glm::distance(a, eye) > radius) continue;
            out.add(a + up, b + up, colors::kRejected[static_cast<std::size_t>(r.reason)]);
        }
    }
    for (nav::NodeId id : near_) {
        if (out.full()) break;
        const nav::NavNode& n = graph_.node(id);
        const bool waypoint = n.kind != nav::NodeKind::Generated;
        if ((n.flags & nav::kNodeBlocked) != 0) {
            cross(n.position, 0.3f, colors::kBlocked);
        } else if (waypoint && (debug_mask_ & nav_debug::kWaypoints) != 0) {
            // A diamond (octahedron) standing on the node.
            const float s = 0.3f;
            const std::uint32_t c = n.kind == nav::NodeKind::Special ? colors::kSpecial : colors::kWaypoint;
            const glm::vec3 bottom = n.position + up, top = bottom + glm::vec3(0, 4.0f * s, 0);
            const glm::vec3 mid = bottom + glm::vec3(0, 2.0f * s, 0);
            const std::array<glm::vec3, 4> side = {mid + glm::vec3(s, 0, 0), mid + glm::vec3(0, 0, s),
                                                   mid - glm::vec3(s, 0, 0), mid - glm::vec3(0, 0, s)};
            for (std::size_t k = 0; k < 4; ++k) {
                out.add(top, side[k], c);
                out.add(bottom, side[k], c);
                out.add(side[k], side[(k + 1) % 4], c);
            }
        } else if (!waypoint && (debug_mask_ & nav_debug::kNodes) != 0) {
            cross(n.position, 0.15f, (n.flags & nav::kNodeWater) != 0 ? colors::kWaterNode : colors::kNode);
        }
        for (const nav::NavEdge& e : graph_.edges(id)) {
            const bool paired = (e.flags & nav::kEdgePaired) != 0;
            if (paired && (e.to < id || (debug_mask_ & nav_debug::kEdges) == 0)) continue;  // drawn once
            if (!paired && (debug_mask_ & nav_debug::kOneWay) == 0) continue;
            const glm::vec3 a = n.position + up, b = graph_.node(e.to).position + up;
            std::uint32_t c = paired ? colors::kEdge : colors::kOneWay;
            if (e.kind == nav::EdgeKind::Swim) c = colors::kSwim;
            if ((e.flags & nav::kEdgeExplicit) != 0) c = colors::kExplicit;
            out.add(a, b, c);
            if (!paired) {  // an arrow head at the target end
                const glm::vec3 d = b - a;
                const float len = glm::length(d);
                if (len > 1e-3f) {
                    const glm::vec3 f = d / len;
                    glm::vec3 side = glm::cross(f, glm::vec3(0, 1, 0));
                    if (glm::length(side) < 1e-3f) side = glm::vec3(1, 0, 0);
                    side = glm::normalize(side) * std::min(0.15f, 0.25f * len);
                    const glm::vec3 tip = b - f * std::min(0.2f, 0.2f * len);
                    const glm::vec3 back = tip - f * std::min(0.3f, 0.3f * len);
                    out.add(tip, back + side, c);
                    out.add(tip, back - side, c);
                }
            }
        }
    }
    stats_.debug_lines = out.size() - first;
    label_.clear();  // keeps capacity: no allocation once it has grown
    std::format_to(std::back_inserter(label_), "Navigation view (N): {} nodes, {} edges, {} lines{}   build {:.0f} ms{}",
                   graph_.node_count(), graph_.edge_count(), stats_.debug_lines, out.truncated ? " (capped)" : "",
                   stats_.build_ms, stats_.from_cache ? " (cache)" : (ready() ? "" : " (building)"));
}

}  // namespace engine
