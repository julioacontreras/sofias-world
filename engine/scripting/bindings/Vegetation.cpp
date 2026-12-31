// The running scene's vegetation, read-only (README "Vegetation"; engine/rendering/README.md).
//
// vegetation.*:
//   vegetation.distribution() -> string   "poisson" or "grid" (the vegetation component's
//                                         distribution), "none" without one
//   vegetation.layers() -> { {name =, kind =, instances =, radius =, clearance =}, ... }
//                                         the drawn layers: kind "terrain" (scattered on the
//                                         terrain), "foliage" (on mesh_renderer models) or "static"
//                                         (mesh_renderer entities with an impostor); radius is the
//                                         Poisson radius in metres (0 for the grid and static
//                                         layers); instances is how many were placed
//   vegetation.blast(center, radius, strength) -> felled, removed
//                                         a blast (README "Falling trees"): trees of layers with
//                                         `fall` fall away from the centre, small plants are torn
//                                         away in the core, a wave bends the rest; dynamic bodies
//                                         in the radius are pushed. radius 0.5..200 m, strength
//                                         0..100: the push falls off linearly to 0 at the
//                                         radius; a tree falls where it beats its layer's
//                                         fall.strength (x 0.8..1.2 per tree)
//   vegetation.fell(point, radius, [direction]) -> count
//                                         fells every tree (a layer with `fall` or a trunk
//                                         collider) within radius, toward direction (horizontal;
//                                         default away from the point)
//   vegetation.restore()                  every fallen or removed instance stands again
//   vegetation.fallen() -> count          trees fallen since the scene started (or restore)
//   vegetation.set_mask(layer, { width =, depth =, values = {...} } | nil)
//                                         a terrain layer's placement mask (README "Vegetation",
//                                         "Placement masks"): a density factor 0..1 per node of a
//                                         width x depth grid over the terrain's square, row-major
//                                         (j along +z), sampled bilinearly; nil removes it. The
//                                         vegetation is scattered again on a worker (one scatter
//                                         for every change made in the same frame)
//   vegetation.scattering() -> boolean    a new scatter is waiting or running

#include "scripting/bindings/Bindings.h"

#include <cmath>
#include <format>
#include <memory>
#include <tuple>
#include <vector>

#include "simulation/VegetationScatter.h"

namespace engine::bindings {

namespace {

glm::vec3 finite(const glm::vec3& v, const char* fn, const char* what) {
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) {
        throw sol::error(std::format("{}: {} must have finite components", fn, what));
    }
    return v;
}

// { width = W, depth = D, values = { ... } }: a W x D grid of numbers, row-major (j along +z).
// Every value finite and within [lo, hi]. Throws with `fn` on bad input.
void read_grid(const sol::table& t, const char* fn, double lo, double hi, std::uint32_t& width, std::uint32_t& depth,
               std::vector<float>& values) {
    auto size = [&](const char* key) {
        const sol::object o = t[key];
        if (o.get_type() != sol::type::number) throw sol::error(std::format("{}: {} must be a number", fn, key));
        const double d = o.as<double>();
        if (!(d >= 2.0 && d <= 65536.0) || d != std::floor(d)) {
            throw sol::error(std::format("{}: {} must be a whole number of at least 2", fn, key));
        }
        return static_cast<std::uint32_t>(d);
    };
    width = size("width");
    depth = size("depth");
    const sol::object vo = t["values"];
    if (vo.get_type() != sol::type::table) throw sol::error(std::format("{}: values must be a table of numbers", fn));
    const sol::table v = vo.as<sol::table>();
    const std::size_t n = std::size_t{width} * depth;
    if (v.size() != n) {
        throw sol::error(std::format("{}: values must hold width x depth = {} numbers, got {}", fn, n, v.size()));
    }
    values.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const sol::object x = v.raw_get<sol::object>(i + 1);
        if (x.get_type() != sol::type::number) throw sol::error(std::format("{}: values[{}] is not a number", fn, i + 1));
        const double d = x.as<double>();
        if (!std::isfinite(d) || d < lo || d > hi) {
            throw sol::error(std::format("{}: values[{}] = {} must be between {} and {}", fn, i + 1, d, lo, hi));
        }
        values[i] = static_cast<float>(d);
    }
}

}  // namespace

void bind_vegetation(ScriptHost::Impl& host) {
    ScriptHost::Impl* h = &host;
    sol::table v = host.lua.create_named_table("vegetation");
    v["distribution"] = [h]() { return h->context.vegetation_distribution; };
    v["layers"] = [h](sol::this_state s) {
        sol::state_view lua(s);
        sol::table out = lua.create_table();
        if (!h->context.vegetation_layers) return out;
        int i = 1;
        for (const ScriptContext::VegetationLayerInfo& l : h->context.vegetation_layers()) {
            sol::table t = lua.create_table();
            t["name"] = l.name;
            t["kind"] = l.kind;
            t["instances"] = static_cast<double>(l.instances);
            t["radius"] = l.radius;
            t["clearance"] = l.clearance;
            out[i++] = t;
        }
        return out;
    };
    v["blast"] = [h](const glm::vec3& center, float radius, float strength) {
        finite(center, "vegetation.blast(center, radius, strength)", "center");
        if (!(radius >= 0.5f && radius <= 200.0f)) {
            throw sol::error("vegetation.blast(center, radius, strength): radius must be 0.5 to 200 m");
        }
        if (!(strength >= 0.0f && strength <= 100.0f)) {
            throw sol::error("vegetation.blast(center, radius, strength): strength must be 0 to 100");
        }
        ScriptContext::VegetationBlastResult r;
        if (h->context.vegetation_blast) r = h->context.vegetation_blast(center, radius, strength);
        return std::make_tuple(static_cast<double>(r.felled), static_cast<double>(r.removed));
    };
    v["fell"] = [h](const glm::vec3& point, float radius, sol::optional<glm::vec3> direction) {
        finite(point, "vegetation.fell(point, radius, [direction])", "point");
        if (!(radius > 0.0f && radius <= 200.0f)) {
            throw sol::error("vegetation.fell(point, radius, [direction]): radius must be above 0 and at most 200 m");
        }
        const glm::vec3 dir = direction ? finite(*direction, "vegetation.fell(point, radius, [direction])", "direction")
                                        : glm::vec3(0.0f);
        return static_cast<double>(h->context.vegetation_fell ? h->context.vegetation_fell(point, radius, dir) : 0u);
    };
    v["restore"] = [h]() {
        if (h->context.vegetation_restore) h->context.vegetation_restore();
    };
    v["fallen"] = [h]() {
        return static_cast<double>(h->context.vegetation_fallen ? h->context.vegetation_fallen() : 0u);
    };
    v["set_mask"] = [h](const std::string& layer, const sol::object& mask) {
        constexpr const char* fn = "vegetation.set_mask(layer, mask)";
        if (!h->context.vegetation_set_mask) throw sol::error(std::format("{}: the scene has no vegetation", fn));
        std::shared_ptr<vegetation::PlacementMask> m;
        if (mask.get_type() == sol::type::table) {
            m = std::make_shared<vegetation::PlacementMask>();
            read_grid(mask.as<sol::table>(), fn, 0.0, 1.0, m->width, m->depth, m->values);
        } else if (mask.get_type() != sol::type::lua_nil && mask.get_type() != sol::type::none) {
            throw sol::error(std::format("{}: mask must be a table {{ width, depth, values }} or nil", fn));
        }
        std::string error;
        if (!h->context.vegetation_set_mask(layer, std::move(m), error)) throw sol::error(std::format("{}: {}", fn, error));
    };
    v["scattering"] = [h]() { return h->context.vegetation_scattering ? h->context.vegetation_scattering() : false; };
}

}  // namespace engine::bindings
