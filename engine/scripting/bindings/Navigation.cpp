// Navigation graph (engine/navigation/README.md): the scene's `navigation` component, its
// waypoints (`nav_waypoint`) and declared links (`nav_link`). Nodes are integers (stable while
// the scene lives: a removed node's number is never reused). Positions are vec3 (the feet of a
// unit standing there).
//
//   nav.exists() -> bool                 the scene has a `navigation` component
//   nav.ready() -> bool                  its build is done (a spread build takes some frames)
//   nav.node_count() / nav.edge_count() -> integer
//   nav.nearest(position, [max_distance]) -> node | nil     3D: under a bridge, the node on the
//                                        level of `position`. Default max_distance: 2 x spacing.
//   nav.position(node) -> vec3 | nil
//   nav.node_of(entity) -> node | nil    the node of an entity's nav_waypoint
//   nav.find_path(from, to, [profile]) -> { nodes = {node...}, points = {vec3...}, cost = n } | nil
//   nav.reachable(from, budget, [profile]) -> { {node =, position =, cost =}, ... }
//                                        every node whose cost from `from` is <= budget (a turn's
//                                        movement area), cheapest first, `from` included
//   nav.path_to(node) -> route | nil     the route to `node` inside the last nav.reachable() area
//                                        (no new search), in the shape of nav.find_path's
//     from / to: a node or a vec3 (the nearest node to it).
//     profile: the name of one of the component's profiles, or a table with any of max_slope
//              (degrees), max_step (m), cost_scale, climb, swim, fly, special. Default: every
//              edge is allowed.
//   nav.add_waypoint(position, [opts]) -> node     opts: kind = "manual" | "special",
//                                        connect = true (to the nodes around it, by the same rules
//                                        as generated nodes) | false (nav.link only)
//   nav.link(a, b, [opts]) -> bool       a declared connection (never regenerated). opts: kind =
//                                        "walk" | "climb" | "swim" | "fly" | "special",
//                                        bidirectional = true, cost (default: the distance),
//                                        cost_back (default: cost)
//   nav.unlink(a, b) -> bool             removes a -> b and b -> a
//   nav.set_blocked(node, blocked)       a blocked node is never entered (a unit standing on it)
//   nav.rebuild([center, radius])        the generated part of the graph again, in the horizontal
//                                        disc (center, radius) or everywhere; waypoints and links stay
//   nav.set_debug(layers)                what the navigation view (N) draws: true / false (it on or
//                                        off), or a table of booleans: nodes, waypoints, edges,
//                                        one_way, rejected, path, area (absent keys keep their value)
//   nav.stats() -> table                 nodes, edges, generated, waypoints, rejected, truncated,
//                                        from_cache, build_ms, build_frames, ready
//   nav.profiles() -> {string}           the component's profile names
//
// Without a `navigation` component, nav.exists() is false, the counts are 0 and every other
// function is an error. Ids of nodes that do not exist are errors.

#include <cmath>
#include <format>
#include <string>

#include <glm/glm.hpp>

#include "navigation/SceneNavigation.h"
#include "scripting/bindings/Bindings.h"

namespace engine::bindings {
namespace {

SceneNavigation& require_nav(ScriptHost::Impl* h, const char* fn) {
    SceneNavigation* n = h->context.navigation;
    if (n == nullptr || !n->active()) {
        throw sol::error(std::format("{}: the scene has no navigation graph (add a \"navigation\" component to an "
                                     "entity of the scene file)",
                                     fn));
    }
    return *n;
}

nav::NodeId node_arg(const SceneNavigation& n, double v, const char* fn) {
    if (!std::isfinite(v) || v < 0.0 || v != std::floor(v) || v >= static_cast<double>(nav::NodeId::kInvalid)) {
        throw sol::error(std::format("{}: a node must be a whole number >= 0, got {}", fn, v));
    }
    const nav::NodeId id{static_cast<std::uint32_t>(v)};
    if (!n.graph().valid(id)) throw sol::error(std::format("{}: node {} does not exist", fn, id.value));
    return id;
}

float default_reach(const SceneNavigation& n) { return std::max(2.0f * n.desc().spacing, 3.0f); }

// A node, or the nearest node to a vec3 (an error if there is none within reach).
nav::NodeId node_or_position(const SceneNavigation& n, const sol::object& o, const char* fn, const char* what) {
    if (o.get_type() == sol::type::number) return node_arg(n, o.as<double>(), fn);
    if (o.is<glm::vec3>()) {
        const glm::vec3 p = o.as<glm::vec3>();
        if (!std::isfinite(p.x + p.y + p.z)) throw sol::error(std::format("{}: {} must be finite", fn, what));
        const nav::NodeId id = n.nearest(p, default_reach(n));
        if (!id.valid()) {
            throw sol::error(std::format("{}: no node within {:.1f} m of {} ({:.2f}, {:.2f}, {:.2f})", fn,
                                         default_reach(n), what, p.x, p.y, p.z));
        }
        return id;
    }
    throw sol::error(std::format("{}: {} must be a node (integer) or a vec3", fn, what));
}

nav::NavProfile profile_arg(const SceneNavigation& n, const sol::optional<sol::object>& o, const char* fn) {
    if (!o || o->get_type() == sol::type::lua_nil) return SceneNavigation::default_profile();
    if (o->get_type() == sol::type::string) {
        const std::string name = o->as<std::string>();
        if (const nav::NavProfile* p = n.profile(name)) return *p;
        std::string list;
        for (const nav::NamedProfile& p : n.desc().profiles) list += std::format("{}\"{}\"", list.empty() ? "" : ", ", p.name);
        throw sol::error(std::format("{}: unknown profile \"{}\"; the scene's profiles are {}", fn, name,
                                     list.empty() ? std::string("none") : list));
    }
    if (o->get_type() != sol::type::table) {
        throw sol::error(std::format("{}: profile must be a profile name or a table", fn));
    }
    nav::NavProfile p;
    for (const auto& [k, v] : o->as<sol::table>()) {
        const std::string key = k.get_type() == sol::type::string ? k.as<std::string>() : std::string();
        const auto number = [&](double min, double max) {
            if (v.get_type() != sol::type::number) throw sol::error(std::format("{}: profile.{} must be a number", fn, key));
            const double x = v.as<double>();
            if (!std::isfinite(x) || x < min || x > max) {
                throw sol::error(std::format("{}: profile.{} must be from {} to {}, got {}", fn, key, min, max, x));
            }
            return static_cast<float>(x);
        };
        const auto flag = [&] {
            if (v.get_type() != sol::type::boolean) {
                throw sol::error(std::format("{}: profile.{} must be true or false", fn, key));
            }
            return v.as<bool>();
        };
        if (key == "max_slope") {
            p.max_slope_radians = glm::radians(number(0.0, 90.0));
        } else if (key == "max_step") {
            p.max_step = number(0.0, 1000.0);
        } else if (key == "cost_scale") {
            p.cost_scale = number(0.01, 1000.0);
        } else if (key == "climb") {
            p.climb = flag();
        } else if (key == "swim") {
            p.swim = flag();
        } else if (key == "fly") {
            p.fly = flag();
        } else if (key == "special") {
            p.special = flag();
        } else {
            throw sol::error(std::format("{}: unknown profile key '{}'; expected max_slope, max_step, cost_scale, "
                                         "climb, swim, fly or special",
                                         fn, key));
        }
    }
    return p;
}

double cost_arg(const sol::object& v, const char* fn, const char* what) {
    if (v.get_type() != sol::type::number) throw sol::error(std::format("{}: {} must be a number", fn, what));
    const double x = v.as<double>();
    if (!std::isfinite(x) || x < 0.0) throw sol::error(std::format("{}: {} must be >= 0, got {}", fn, what, x));
    return x;
}

sol::table route_table(sol::state_view lua, const SceneNavigation& n, const nav::PathResult& r) {
    sol::table t = lua.create_table();
    sol::table nodes = lua.create_table(static_cast<int>(r.nodes.size()), 0);
    sol::table points = lua.create_table(static_cast<int>(r.nodes.size()), 0);
    int i = 1;
    for (nav::NodeId id : r.nodes) {
        nodes[i] = id.value;
        points[i] = n.graph().node(id).position;
        ++i;
    }
    t["nodes"] = nodes;
    t["points"] = points;
    t["cost"] = r.cost;
    return t;
}

}  // namespace

void bind_navigation(ScriptHost::Impl& host) {
    sol::table nav = host.lua.create_named_table("nav");
    ScriptHost::Impl* h = &host;

    nav["exists"] = [h] { return h->context.navigation != nullptr && h->context.navigation->active(); };
    nav["ready"] = [h] { return h->context.navigation != nullptr && h->context.navigation->ready(); };
    nav["node_count"] = [h]() -> std::size_t {
        const SceneNavigation* n = h->context.navigation;
        return n != nullptr && n->active() ? n->graph().node_count() : 0;
    };
    nav["edge_count"] = [h]() -> std::size_t {
        const SceneNavigation* n = h->context.navigation;
        return n != nullptr && n->active() ? n->graph().edge_count() : 0;
    };

    nav["nearest"] = [h](const glm::vec3& p, sol::optional<double> max_distance) -> sol::optional<std::uint32_t> {
        constexpr const char* fn = "nav.nearest(position, max_distance)";
        const SceneNavigation& n = require_nav(h, fn);
        if (!std::isfinite(p.x + p.y + p.z)) throw sol::error(std::format("{}: position must be finite", fn));
        double d = max_distance.value_or(default_reach(n));
        if (!std::isfinite(d) || d < 0.0) throw sol::error(std::format("{}: max_distance must be >= 0, got {}", fn, d));
        const nav::NodeId id = n.nearest(p, static_cast<float>(d));
        if (!id.valid()) return sol::nullopt;
        return id.value;
    };
    nav["position"] = [h](double node) -> sol::optional<glm::vec3> {
        constexpr const char* fn = "nav.position(node)";
        const SceneNavigation& n = require_nav(h, fn);
        if (!std::isfinite(node) || node < 0.0 || node >= static_cast<double>(nav::NodeId::kInvalid)) return sol::nullopt;
        const nav::NodeId id{static_cast<std::uint32_t>(node)};
        if (!n.graph().valid(id)) return sol::nullopt;
        return n.graph().node(id).position;
    };
    nav["node_of"] = [h](const LuaEntity& e) -> sol::optional<std::uint32_t> {
        const SceneNavigation& n = require_nav(h, "nav.node_of(entity)");
        e.require_alive("nav.node_of");
        const nav::NodeId id = n.waypoint_of(e.e);
        if (!id.valid()) return sol::nullopt;
        return id.value;
    };

    nav["find_path"] = [h](const sol::object& from, const sol::object& to, sol::optional<sol::object> profile,
                           sol::this_state ts) -> sol::object {
        constexpr const char* fn = "nav.find_path(from, to, profile)";
        SceneNavigation& n = require_nav(h, fn);
        const nav::NodeId a = node_or_position(n, from, fn, "from");
        const nav::NodeId b = node_or_position(n, to, fn, "to");
        const nav::NavProfile p = profile_arg(n, profile, fn);
        nav::PathResult r;
        if (!n.find_path(a, b, p, r)) return sol::lua_nil;
        return route_table(ts, n, r);
    };
    nav["reachable"] = [h](const sol::object& from, double budget, sol::optional<sol::object> profile,
                           sol::this_state ts) {
        constexpr const char* fn = "nav.reachable(from, budget, profile)";
        SceneNavigation& n = require_nav(h, fn);
        if (!std::isfinite(budget) || budget < 0.0) throw sol::error(std::format("{}: budget must be >= 0, got {}", fn, budget));
        const nav::NodeId a = node_or_position(n, from, fn, "from");
        const nav::NavProfile p = profile_arg(n, profile, fn);
        nav::ReachableResult r;
        n.reachable(a, static_cast<float>(budget), p, r);
        sol::state_view lua(ts);
        sol::table t = lua.create_table(static_cast<int>(r.nodes.size()), 0);
        int i = 1;
        for (const nav::ReachableNode& rn : r.nodes) {
            sol::table e = lua.create_table(0, 3);
            e["node"] = rn.node.value;
            e["position"] = n.graph().node(rn.node).position;
            e["cost"] = rn.cost;
            t[i++] = e;
        }
        return t;
    };
    nav["path_to"] = [h](double node, sol::this_state ts) -> sol::object {
        constexpr const char* fn = "nav.path_to(node)";
        const SceneNavigation& n = require_nav(h, fn);
        const nav::NodeId id = node_arg(n, node, fn);
        nav::PathResult r;
        if (!n.path_in_area(id, r)) return sol::lua_nil;
        return route_table(ts, n, r);
    };

    nav["add_waypoint"] = [h](const glm::vec3& p, sol::optional<sol::table> opts) -> std::uint32_t {
        constexpr const char* fn = "nav.add_waypoint(position, opts)";
        SceneNavigation& n = require_nav(h, fn);
        if (!std::isfinite(p.x + p.y + p.z)) throw sol::error(std::format("{}: position must be finite", fn));
        nav::NodeKind kind = nav::NodeKind::Manual;
        bool connect = true;
        if (opts) {
            for (const auto& [k, v] : *opts) {
                const std::string key = k.get_type() == sol::type::string ? k.as<std::string>() : std::string();
                if (key == "kind") {
                    const std::string s = v.get_type() == sol::type::string ? v.as<std::string>() : std::string();
                    if (!nav::parse_node_kind(s, kind) || kind == nav::NodeKind::Generated) {
                        throw sol::error(std::format("{}: opts.kind must be \"manual\" or \"special\"", fn));
                    }
                } else if (key == "connect") {
                    if (v.get_type() != sol::type::boolean) throw sol::error(std::format("{}: opts.connect must be true or false", fn));
                    connect = v.as<bool>();
                } else {
                    throw sol::error(std::format("{}: unknown option '{}'; expected kind or connect", fn, key));
                }
            }
        }
        const nav::NodeId id = n.add_waypoint(p, kind, connect);
        if (!id.valid()) throw sol::error(std::format("{}: the graph is full (max_nodes)", fn));
        return id.value;
    };
    nav["link"] = [h](double a, double b, sol::optional<sol::table> opts) {
        constexpr const char* fn = "nav.link(a, b, opts)";
        SceneNavigation& n = require_nav(h, fn);
        const nav::NodeId na = node_arg(n, a, fn), nb = node_arg(n, b, fn);
        if (na == nb) throw sol::error(std::format("{}: a node cannot link to itself", fn));
        nav::EdgeDesc d;
        bool bidirectional = true;
        if (opts) {
            for (const auto& [k, v] : *opts) {
                const std::string key = k.get_type() == sol::type::string ? k.as<std::string>() : std::string();
                if (key == "kind") {
                    const std::string s = v.get_type() == sol::type::string ? v.as<std::string>() : std::string();
                    if (!nav::parse_edge_kind(s, d.kind)) {
                        throw sol::error(std::format("{}: opts.kind must be \"walk\", \"climb\", \"swim\", \"fly\" or "
                                                     "\"special\"",
                                                     fn));
                    }
                } else if (key == "bidirectional") {
                    if (v.get_type() != sol::type::boolean) {
                        throw sol::error(std::format("{}: opts.bidirectional must be true or false", fn));
                    }
                    bidirectional = v.as<bool>();
                } else if (key == "cost") {
                    d.cost = static_cast<float>(cost_arg(v, fn, "opts.cost"));
                } else if (key == "cost_back") {
                    d.cost_back = static_cast<float>(cost_arg(v, fn, "opts.cost_back"));
                } else {
                    throw sol::error(std::format("{}: unknown option '{}'; expected kind, bidirectional, cost or "
                                                 "cost_back",
                                                 fn, key));
                }
            }
        }
        return n.link(na, nb, d, bidirectional);
    };
    nav["unlink"] = [h](double a, double b) {
        constexpr const char* fn = "nav.unlink(a, b)";
        SceneNavigation& n = require_nav(h, fn);
        return n.unlink(node_arg(n, a, fn), node_arg(n, b, fn));
    };
    nav["set_blocked"] = [h](double node, bool blocked) {
        constexpr const char* fn = "nav.set_blocked(node, blocked)";
        SceneNavigation& n = require_nav(h, fn);
        n.set_blocked(node_arg(n, node, fn), blocked);
    };
    nav["rebuild"] = [h](sol::optional<glm::vec3> center, sol::optional<double> radius) {
        constexpr const char* fn = "nav.rebuild(center, radius)";
        SceneNavigation& n = require_nav(h, fn);
        if (center.has_value() != radius.has_value()) {
            throw sol::error(std::format("{}: give both center and radius, or neither (the whole graph)", fn));
        }
        if (!center) {
            n.rebuild(glm::vec3(0.0f), 0.0f);
            return;
        }
        if (!std::isfinite(center->x + center->y + center->z)) throw sol::error(std::format("{}: center must be finite", fn));
        if (!std::isfinite(*radius) || *radius <= 0.0) throw sol::error(std::format("{}: radius must be > 0, got {}", fn, *radius));
        n.rebuild(*center, static_cast<float>(*radius));
    };
    nav["set_debug"] = [h](const sol::object& layers) {
        constexpr const char* fn = "nav.set_debug(layers)";
        SceneNavigation& n = require_nav(h, fn);
        if (layers.get_type() == sol::type::boolean) {
            n.set_debug_mask(layers.as<bool>() ? nav_debug::kDefault : 0u);
            return;
        }
        if (layers.get_type() != sol::type::table) throw sol::error(std::format("{}: layers must be a boolean or a table", fn));
        struct Layer {
            const char* name;
            std::uint32_t bit;
        };
        static constexpr Layer kLayers[] = {{"nodes", nav_debug::kNodes},     {"waypoints", nav_debug::kWaypoints},
                                            {"edges", nav_debug::kEdges},     {"one_way", nav_debug::kOneWay},
                                            {"rejected", nav_debug::kRejected}, {"path", nav_debug::kPath},
                                            {"area", nav_debug::kArea}};
        std::uint32_t mask = n.debug_mask();
        for (const auto& [k, v] : layers.as<sol::table>()) {
            const std::string key = k.get_type() == sol::type::string ? k.as<std::string>() : std::string();
            const Layer* found = nullptr;
            for (const Layer& l : kLayers) {
                if (key == l.name) found = &l;
            }
            if (found == nullptr) {
                throw sol::error(std::format("{}: unknown layer '{}'; expected nodes, waypoints, edges, one_way, "
                                             "rejected, path or area",
                                             fn, key));
            }
            if (v.get_type() != sol::type::boolean) throw sol::error(std::format("{}: layers.{} must be true or false", fn, key));
            mask = v.as<bool>() ? (mask | found->bit) : (mask & ~found->bit);
        }
        n.set_debug_mask(mask);
    };
    nav["stats"] = [h](sol::this_state ts) {
        const SceneNavigation& n = require_nav(h, "nav.stats()");
        const SceneNavigation::Stats& s = n.stats();
        sol::state_view lua(ts);
        sol::table t = lua.create_table(0, 10);
        t["nodes"] = n.graph().node_count();
        t["edges"] = n.graph().edge_count();
        t["generated"] = s.generated;
        t["waypoints"] = s.waypoints;
        t["rejected"] = s.rejected;
        t["truncated"] = s.truncated;
        t["from_cache"] = s.from_cache;
        t["build_ms"] = s.build_ms;
        t["build_frames"] = s.build_frames;
        t["ready"] = n.ready();
        return t;
    };
    nav["profiles"] = [h](sol::this_state ts) {
        const SceneNavigation& n = require_nav(h, "nav.profiles()");
        sol::state_view lua(ts);
        sol::table t = lua.create_table();
        int i = 1;
        for (const nav::NamedProfile& p : n.desc().profiles) t[i++] = p.name;
        return t;
    };
}

}  // namespace engine::bindings
