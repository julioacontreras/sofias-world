// Terrain queries (Phase 9a). World coordinates in metres; the scene's `terrain` components
// (docs/scene-format.md). The heights are the CPU copy that physics uses: terrain.height is
// the ground a character stands on.
//
// Several terrains (README "Several terrains"): every query looks at all of the scene's
// terrains; an optional last argument, the terrain entity's id, asks one of them only.
// Holes (README "Terrain holes"): a point on a removed triangle has no ground on that terrain.
//
// terrain.*:
//   terrain.exists([id]) -> bool                 the scene has a terrain (and it built)
//   terrain.count() -> integer                   terrains in the scene
//   terrain.ids() -> {string}                    their entity ids, in file order
//   terrain.height(x, z [, id]) -> number or nil world height of the ground at (x, z): the highest
//                                                terrain there that has no hole at the point;
//                                                nil outside every terrain's square
//   terrain.normal(x, z [, id]) -> vec3 or nil   smooth surface normal (unit, up) of that ground
//   terrain.at(x, z) -> string or nil            id of the terrain whose ground terrain.height gives
//   terrain.hole(x, z [, id]) -> bool            (x, z) lies on a hole of a terrain (and on no
//                                                other terrain's ground)
//   terrain.contains(x, z [, id]) -> bool        (x, z) lies on a terrain's square
//   terrain.size([id]) -> number                 side of the (first or named) square in metres
//   terrain.center([id]) -> vec3 or nil          world position of the square's centre at height 0
//   terrain.set_heights{width =, depth =, values = {...}} [, id]
//                                                replaces the (first or named) terrain's heights:
//                                                a width x depth grid of metres above its base,
//                                                row-major (j along +z), corner to corner, resampled
//                                                (Catmull-Rom) to every sample; physics, Lua and the
//                                                drawing follow at once, pending erosion on it is
//                                                dropped and the vegetation is scattered again
//
// Hex grid overlay (README "Hex grid overlay"): lines along the borders of hexagonal cells and a
// color per cell, drawn by the terrain's shader. Without an id these change every terrain's grid
// (the grid is in world coordinates, so it continues across terrains); with one, that terrain's.
// Cells are axial coordinates (q, r); colors are linear, rgb as a vec3 or {r, g, b[, a]}.
//   terrain.set_grid{size, width, color, glow, opacity, orientation, origin, id}
//                                                shows the grid; fields left out keep their value
//                                                (defaults: size 5 m centre to corner, width 0.3 m,
//                                                color white, glow 1 = as bright as a white
//                                                surface in the scene's light, > 1 blooms,
//                                                opacity 1, orientation "pointy" or "flat",
//                                                origin {x, z} of cell (0, 0)'s centre)
//   terrain.set_grid(false [, id])               hides it (its settings and cells stay)
//   terrain.grid([id]) -> table or nil           the settings above plus enabled, cells (count)
//   terrain.set_cell(q, r, color or nil [, id])  fills a cell (alpha = how much it covers the
//                                                ground, default 0.5); nil clears it
//   terrain.clear_cells([id])                    clears every filled cell
//   terrain.cell_at(x, z [, id]) -> q, r         the cell holding a world point
//   terrain.cell_center(q, r [, id]) -> vec3     a cell's centre, on the ground (terrain.height;
//                                                at height 0 off the terrains)

#include <cmath>
#include <format>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "scripting/bindings/Bindings.h"
#include "simulation/HexGrid.h"
#include "simulation/TerrainHeightfield.h"

namespace engine::bindings {
namespace {

using TerrainRef = ScriptContext::TerrainRef;

// { width = W, depth = D, values = { ... } }: a W x D grid of finite numbers, row-major.
void read_heights(const sol::table& t, const char* fn, std::uint32_t& width, std::uint32_t& depth,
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
        if (!std::isfinite(d) || std::abs(d) > 1.0e6) {
            throw sol::error(std::format("{}: values[{}] = {} must be finite metres (|h| <= 1e6)", fn, i + 1, d));
        }
        values[i] = static_cast<float>(d);
    }
}

float finite_arg(double v, const char* fn, const char* name) {
    if (!std::isfinite(v)) throw sol::error(std::format("{}: {} must be a finite number", fn, name));
    return static_cast<float>(v);
}

// The terrains a query looks at: all, or the one named (an unknown id is an error).
template <typename Fn>
void each_terrain(const ScriptHost::Impl& h, const sol::optional<std::string>& id, const char* fn, Fn&& visit) {
    bool found = false;
    for (const TerrainRef& t : h.context.terrains) {
        if (t.heights == nullptr) continue;
        if (id && t.id != *id) continue;
        found = true;
        if (!visit(t)) return;
    }
    if (id && !found) throw sol::error(std::format("{}: no terrain with the entity id \"{}\"", fn, *id));
}

struct Ground {
    const TerrainRef* terrain = nullptr;
    float height = 0.0f;
    glm::vec2 local{0.0f};
    bool hole = false;  // the point is on a hole of some terrain
};

Ground ground_at(const ScriptHost::Impl& h, double x, double z, const sol::optional<std::string>& id, const char* fn) {
    const float wx = finite_arg(x, fn, "x"), wz = finite_arg(z, fn, "z");
    Ground g;
    each_terrain(h, id, fn, [&](const TerrainRef& t) {
        const float lx = wx - t.origin.x, lz = wz - t.origin.z;
        if (!t.heights->contains(lx, lz)) return true;
        if (t.heights->hole_at(lx, lz)) {
            g.hole = true;
            return true;
        }
        const float height = t.origin.y + t.heights->height_at(lx, lz);
        if (g.terrain == nullptr || height > g.height) {
            g.terrain = &t;
            g.height = height;
            g.local = glm::vec2(lx, lz);
        }
        return true;
    });
    return g;
}

const TerrainRef* first_or_named(const ScriptHost::Impl& h, const sol::optional<std::string>& id, const char* fn) {
    const TerrainRef* out = nullptr;
    each_terrain(h, id, fn, [&](const TerrainRef& t) {
        out = &t;
        return false;
    });
    return out;
}

// ---- Hex grid ----------------------------------------------------------------------------

// The grids a call changes: every terrain's, or the named one's (an unknown id is an error).
template <typename Fn>
void each_grid(const ScriptHost::Impl& h, const sol::optional<std::string>& id, const char* fn, Fn&& visit) {
    bool found = false;
    for (const TerrainRef& t : h.context.terrains) {
        if (t.heights == nullptr || t.grid == nullptr) continue;
        if (id && t.id != *id) continue;
        found = true;
        visit(*t.grid);
    }
    if (id && !found) throw sol::error(std::format("{}: no terrain with the entity id \"{}\"", fn, *id));
    if (!found) throw sol::error(std::format("{}: the scene has no terrain", fn));
}

// The grid a query reads: the named terrain's, else the first terrain's.
const terrain::HexGridState* first_grid(const ScriptHost::Impl& h, const sol::optional<std::string>& id, const char* fn) {
    for (const TerrainRef& t : h.context.terrains) {
        if (t.heights == nullptr || t.grid == nullptr) continue;
        if (id && t.id != *id) continue;
        return t.grid;
    }
    if (id) throw sol::error(std::format("{}: no terrain with the entity id \"{}\"", fn, *id));
    return nullptr;
}

float grid_number(const sol::table& o, const char* key, const char* fn, float lo, float hi, float current) {
    const sol::object v = o[key];
    if (!v.valid() || v.get_type() == sol::type::lua_nil) return current;
    if (v.get_type() != sol::type::number) throw sol::error(std::format("{}: {} must be a number", fn, key));
    const double d = v.as<double>();
    if (!std::isfinite(d) || d < lo || d > hi) throw sol::error(std::format("{}: {} must be between {} and {}, got {}", fn, key, lo, hi, d));
    return static_cast<float>(d);
}

// vec3, or {r, g, b} / {r, g, b, a} -> rgba (a stays `alpha` for a vec3 or a 3-list).
glm::vec4 grid_color(const sol::object& v, const char* fn, const char* what, float alpha) {
    glm::vec4 out(1.0f, 1.0f, 1.0f, alpha);
    if (v.is<glm::vec3>()) {
        out = glm::vec4(v.as<glm::vec3>(), alpha);
    } else if (v.get_type() == sol::type::table) {
        const sol::table t = v.as<sol::table>();
        const std::size_t n = t.size();
        if (n != 3 && n != 4) throw sol::error(std::format("{}: {} must be a vec3 or a list {{r, g, b, [a]}}", fn, what));
        for (std::size_t i = 0; i < n; ++i) {
            const sol::object c = t[i + 1];
            if (c.get_type() != sol::type::number) throw sol::error(std::format("{}: {} must hold numbers", fn, what));
            out[static_cast<int>(i)] = static_cast<float>(c.as<double>());
        }
    } else {
        throw sol::error(std::format("{}: {} must be a vec3 or a list {{r, g, b, [a]}}", fn, what));
    }
    if (!(out.x >= 0.0f && out.y >= 0.0f && out.z >= 0.0f && out.w >= 0.0f) || !std::isfinite(out.x + out.y + out.z + out.w)) {
        throw sol::error(std::format("{}: {} components must be finite numbers of 0 or more", fn, what));
    }
    return out;
}

// Reads set_grid's table over `g` (fields left out keep their value).
terrain::HexGridDesc read_grid(const sol::table& o, terrain::HexGridDesc g, const char* fn) {
    static constexpr const char* kKeys[] = {"size", "width", "color", "glow", "opacity", "orientation", "origin", "id"};
    for (const auto& [k, v] : o) {
        (void)v;
        const std::string key = k.get_type() == sol::type::string ? k.as<std::string>() : std::string();
        bool known = false;
        for (const char* name : kKeys) known = known || key == name;
        if (!known) {
            throw sol::error(std::format("{}: unknown field '{}'; expected size, width, color, glow, opacity, orientation, "
                                         "origin or id",
                                         fn, key));
        }
    }
    g.enabled = true;
    g.size = grid_number(o, "size", fn, 0.25f, 1000.0f, g.size);
    g.width = grid_number(o, "width", fn, 0.0f, 1000.0f, g.width);
    if (g.width > g.size) throw sol::error(std::format("{}: width ({}) must not exceed size ({})", fn, g.width, g.size));
    g.glow = grid_number(o, "glow", fn, 0.0f, 100.0f, g.glow);
    g.opacity = grid_number(o, "opacity", fn, 0.0f, 1.0f, g.opacity);
    if (const sol::object c = o["color"]; c.valid() && c.get_type() != sol::type::lua_nil) {
        g.color = glm::vec3(grid_color(c, fn, "color", 1.0f));
    }
    if (const sol::object v = o["orientation"]; v.valid() && v.get_type() != sol::type::lua_nil) {
        const std::string s = v.get_type() == sol::type::string ? v.as<std::string>() : std::string();
        if (s != "pointy" && s != "flat") throw sol::error(std::format("{}: orientation must be \"pointy\" or \"flat\"", fn));
        g.flat = s == "flat";
    }
    if (const sol::object v = o["origin"]; v.valid() && v.get_type() != sol::type::lua_nil) {
        glm::vec2 p(0.0f);
        if (v.is<glm::vec3>()) {
            const glm::vec3 w = v.as<glm::vec3>();
            p = glm::vec2(w.x, w.z);
        } else if (v.get_type() == sol::type::table && v.as<sol::table>().size() == 2) {
            const sol::table t = v.as<sol::table>();
            const sol::object x = t[1], z = t[2];
            if (x.get_type() != sol::type::number || z.get_type() != sol::type::number) {
                throw sol::error(std::format("{}: origin must be {{x, z}} or a vec3", fn));
            }
            p = glm::vec2(static_cast<float>(x.as<double>()), static_cast<float>(z.as<double>()));
        } else {
            throw sol::error(std::format("{}: origin must be {{x, z}} or a vec3", fn));
        }
        if (!std::isfinite(p.x + p.y)) throw sol::error(std::format("{}: origin must be finite", fn));
        g.origin = p;
    }
    return g;
}

glm::ivec2 cell_arg(double q, double r, const char* fn) {
    auto one = [&](double v, const char* name) {
        if (!std::isfinite(v) || v != std::floor(v) || std::abs(v) > terrain::kHexCoordLimit) {
            throw sol::error(std::format("{}: {} must be a whole number from {} to {}", fn, name, -terrain::kHexCoordLimit,
                                         terrain::kHexCoordLimit));
        }
        return static_cast<int>(v);
    };
    return glm::ivec2(one(q, "q"), one(r, "r"));
}

}  // namespace

void bind_terrain(ScriptHost::Impl& host) {
    ScriptHost::Impl* h = &host;
    sol::table terrain = host.lua.create_named_table("terrain");
    terrain["exists"] = [h](sol::optional<std::string> id) {
        if (!id) return h->context.terrains[0].heights != nullptr;
        for (const TerrainRef& t : h->context.terrains) {
            if (t.heights != nullptr && t.id == *id) return true;
        }
        return false;
    };
    terrain["count"] = [h]() {
        int n = 0;
        for (const TerrainRef& t : h->context.terrains) n += t.heights != nullptr ? 1 : 0;
        return n;
    };
    terrain["ids"] = [h](sol::this_state s) {
        sol::state_view lua(s);
        sol::table out = lua.create_table();
        int i = 1;
        for (const TerrainRef& t : h->context.terrains) {
            if (t.heights != nullptr) out[i++] = t.id;
        }
        return out;
    };
    terrain["contains"] = [h](double x, double z, sol::optional<std::string> id) {
        const char* fn = "terrain.contains(x, z)";
        const float wx = finite_arg(x, fn, "x"), wz = finite_arg(z, fn, "z");
        bool inside = false;
        each_terrain(*h, id, fn, [&](const TerrainRef& t) {
            inside = t.heights->contains(wx - t.origin.x, wz - t.origin.z);
            return !inside;
        });
        return inside;
    };
    terrain["height"] = [h](double x, double z, sol::optional<std::string> id) -> std::optional<float> {
        const Ground g = ground_at(*h, x, z, id, "terrain.height(x, z)");
        if (g.terrain == nullptr) return std::nullopt;
        return g.height;
    };
    terrain["normal"] = [h](double x, double z, sol::optional<std::string> id) -> std::optional<glm::vec3> {
        const Ground g = ground_at(*h, x, z, id, "terrain.normal(x, z)");
        if (g.terrain == nullptr) return std::nullopt;
        return g.terrain->heights->normal_at(g.local.x, g.local.y);
    };
    terrain["at"] = [h](double x, double z) -> std::optional<std::string> {
        const Ground g = ground_at(*h, x, z, sol::nullopt, "terrain.at(x, z)");
        if (g.terrain == nullptr) return std::nullopt;
        return g.terrain->id;
    };
    terrain["hole"] = [h](double x, double z, sol::optional<std::string> id) {
        const Ground g = ground_at(*h, x, z, id, "terrain.hole(x, z)");
        return g.hole && g.terrain == nullptr;
    };
    terrain["size"] = [h](sol::optional<std::string> id) {
        const TerrainRef* t = first_or_named(*h, id, "terrain.size()");
        return t != nullptr ? t->heights->size : 0.0f;
    };
    terrain["center"] = [h](sol::optional<std::string> id) -> std::optional<glm::vec3> {
        const TerrainRef* t = first_or_named(*h, id, "terrain.center()");
        if (t == nullptr) return std::nullopt;
        return t->origin + glm::vec3(0.5f * t->heights->size, 0.0f, 0.5f * t->heights->size);
    };
    // Run-time erosion (README "Run-time erosion").
    terrain["erode"] = [h](double x, double z, double radius, sol::optional<sol::table> options,
                           sol::optional<std::string> id) -> std::uint64_t {
        const char* fn = "terrain.erode(x, z, radius)";
        if (!h->context.terrain_erode) throw sol::error(std::format("{}: run-time erosion is not available here", fn));
        ScriptContext::TerrainErode r;
        r.center = glm::vec2(finite_arg(x, fn, "x"), finite_arg(z, fn, "z"));
        r.radius = finite_arg(radius, fn, "radius");
        // The terrain: the named one, else the first whose square holds the centre.
        bool found = false;
        for (std::size_t k = 0; k < h->context.terrains.size() && !found; ++k) {
            const TerrainRef& t = h->context.terrains[k];
            if (t.heights == nullptr) continue;
            if (id ? t.id == *id : t.heights->contains(r.center.x - t.origin.x, r.center.y - t.origin.z)) {
                r.index = k;
                found = true;
            }
        }
        if (!found) {
            if (id) throw sol::error(std::format("{}: no terrain with the entity id \"{}\"", fn, *id));
            return 0;  // off every terrain: nothing to erode
        }
        r.droplets = 2000;
        if (options) {
            const sol::table& o = *options;
            auto num = [&](const char* key, double lo, double hi, double fallback) {
                const sol::object v = o[key];
                if (!v.valid() || v.get_type() == sol::type::lua_nil) return fallback;
                if (v.get_type() != sol::type::number) throw sol::error(std::format("{}: {} must be a number", fn, key));
                const double d = v.as<double>();
                if (!std::isfinite(d) || d < lo || d > hi) {
                    throw sol::error(std::format("{}: {} must be between {} and {}", fn, key, lo, hi));
                }
                return d;
            };
            terrain::TerrainErosion& e = r.params;
            r.droplets = static_cast<std::uint32_t>(num("droplets", 0, 1.0e6, r.droplets));
            e.thermal_iterations = static_cast<std::uint32_t>(num("thermal", 0, 200, 0));
            e.strength = static_cast<float>(num("strength", 0, 4, e.strength));
            e.steps = static_cast<std::uint32_t>(num("steps", 8, 256, e.steps));
            e.inertia = static_cast<float>(num("inertia", 0, 0.95, e.inertia));
            e.capacity = static_cast<float>(num("capacity", 0, 64, e.capacity));
            e.erode = static_cast<float>(num("erode", 0, 1, e.erode));
            e.deposit = static_cast<float>(num("deposit", 0, 1, e.deposit));
            e.evaporate = static_cast<float>(num("evaporate", 0, 0.5, e.evaporate));
            e.radius = static_cast<float>(num("brush", 1, 8, e.radius));
            e.talus = static_cast<float>(num("talus", 1, 89, e.talus));
            e.thermal_rate = static_cast<float>(num("thermal_rate", 0, 1, e.thermal_rate));
            r.seed = static_cast<std::uint32_t>(num("seed", 0, 4294967295.0, 0));
        }
        std::string error;
        const std::uint64_t request = h->context.terrain_erode(r, error);
        if (request == 0) throw sol::error(std::format("{}: {}", fn, error));
        return request;
    };
    terrain["set_heights"] = [h](const sol::table& grid, sol::optional<std::string> id) {
        constexpr const char* fn = "terrain.set_heights{width, depth, values}";
        if (!h->context.terrain_set_heights) throw sol::error(std::format("{}: not available here", fn));
        std::size_t index = h->context.terrains.size();
        for (std::size_t k = 0; k < h->context.terrains.size(); ++k) {
            const TerrainRef& t = h->context.terrains[k];
            if (t.heights != nullptr && (!id || t.id == *id)) {
                index = k;
                break;
            }
        }
        if (index == h->context.terrains.size()) {
            throw sol::error(id ? std::format("{}: no terrain with the entity id \"{}\"", fn, *id)
                                : std::format("{}: the scene has no terrain", fn));
        }
        std::uint32_t width = 0, depth = 0;
        std::vector<float> values;
        read_heights(grid, fn, width, depth, values);
        std::string error;
        if (!h->context.terrain_set_heights(index, width, depth, values, error)) {
            throw sol::error(std::format("{}: {}", fn, error));
        }
    };
    terrain["erosion_pending"] = [h]() -> std::size_t {
        return h->context.terrain_erosion_pending ? h->context.terrain_erosion_pending() : 0;
    };

    // Hex grid overlay (README "Hex grid overlay").
    terrain["set_grid"] = [h](const sol::object& settings, sol::optional<std::string> id) {
        constexpr const char* fn = "terrain.set_grid(settings)";
        if (settings.get_type() == sol::type::boolean) {
            const bool on = settings.as<bool>();
            each_grid(*h, id, fn, [&](terrain::HexGridState& g) {
                if (g.desc.enabled == on) return;
                g.desc.enabled = on;
                ++g.version;
            });
            return;
        }
        if (settings.get_type() != sol::type::table) throw sol::error(std::format("{}: settings must be a table or a boolean", fn));
        const sol::table o = settings.as<sol::table>();
        if (const sol::object v = o["id"]; v.valid() && v.get_type() != sol::type::lua_nil) {
            if (v.get_type() != sol::type::string) throw sol::error(std::format("{}: id must be a string", fn));
            if (id && *id != v.as<std::string>()) throw sol::error(std::format("{}: two different ids", fn));
            id = v.as<std::string>();
        }
        // Read once against the first grid (errors before anything changes), then apply the same
        // fields to each grid.
        const terrain::HexGridState* first = first_grid(*h, id, fn);
        if (first == nullptr) throw sol::error(std::format("{}: the scene has no terrain", fn));
        (void)read_grid(o, first->desc, fn);
        each_grid(*h, id, fn, [&](terrain::HexGridState& g) {
            const terrain::HexGridDesc d = read_grid(o, g.desc, fn);
            if (d == g.desc) return;
            g.desc = d;
            ++g.version;
        });
    };
    terrain["grid"] = [h](sol::this_state s, sol::optional<std::string> id) -> sol::object {
        const terrain::HexGridState* g = first_grid(*h, id, "terrain.grid()");
        if (g == nullptr) return sol::lua_nil;
        sol::state_view lua(s);
        const terrain::HexGridDesc& d = g->desc;
        sol::table t = lua.create_table();
        t["enabled"] = d.enabled;
        t["size"] = d.size;
        t["width"] = d.width;
        t["color"] = d.color;
        t["glow"] = d.glow;
        t["opacity"] = d.opacity;
        t["orientation"] = d.flat ? "flat" : "pointy";
        t["origin"] = lua.create_table_with(1, d.origin.x, 2, d.origin.y);
        t["cells"] = g->cells.size();
        return t;
    };
    terrain["set_cell"] = [h](double q, double r, const sol::object& color, sol::optional<std::string> id) {
        constexpr const char* fn = "terrain.set_cell(q, r, color)";
        const glm::ivec2 cell = cell_arg(q, r, fn);
        const std::uint32_t key = terrain::hex_key(cell);
        if (!color.valid() || color.get_type() == sol::type::lua_nil) {
            each_grid(*h, id, fn, [&](terrain::HexGridState& g) {
                if (g.cells.erase(key) > 0) ++g.version;
            });
            return;
        }
        glm::vec4 c = grid_color(color, fn, "color", 0.5f);
        if (c.w > 1.0f) throw sol::error(std::format("{}: alpha must be from 0 to 1, got {}", fn, c.w));
        c = glm::vec4(glm::min(glm::vec3(c), glm::vec3(1.0f)), c.w);  // stored as 8 bits per channel
        each_grid(*h, id, fn, [&](terrain::HexGridState& g) {
            auto it = g.cells.find(key);
            if (it == g.cells.end() && g.cells.size() >= terrain::kMaxHexCells) {
                throw sol::error(std::format("{}: a terrain holds at most {} filled cells; clear some first", fn,
                                             terrain::kMaxHexCells));
            }
            if (it != g.cells.end() && it->second == c) return;
            g.cells[key] = c;
            ++g.version;
        });
    };
    terrain["clear_cells"] = [h](sol::optional<std::string> id) {
        each_grid(*h, id, "terrain.clear_cells()", [&](terrain::HexGridState& g) {
            if (g.cells.empty()) return;
            g.cells.clear();
            ++g.version;
        });
    };
    terrain["cell_at"] = [h](double x, double z, sol::optional<std::string> id) -> std::tuple<sol::object, sol::object> {
        constexpr const char* fn = "terrain.cell_at(x, z)";
        const glm::vec2 p(finite_arg(x, fn, "x"), finite_arg(z, fn, "z"));
        const terrain::HexGridState* g = first_grid(*h, id, fn);
        const terrain::HexGridDesc d = g != nullptr ? g->desc : terrain::HexGridDesc{};
        const glm::ivec2 c = terrain::hex_cell_at(d, p);
        sol::state_view lua(h->lua);
        return {sol::make_object(lua, c.x), sol::make_object(lua, c.y)};
    };
    terrain["cell_center"] = [h](double q, double r, sol::optional<std::string> id) {
        constexpr const char* fn = "terrain.cell_center(q, r)";
        const glm::ivec2 cell = cell_arg(q, r, fn);
        const terrain::HexGridState* g = first_grid(*h, id, fn);
        const terrain::HexGridDesc d = g != nullptr ? g->desc : terrain::HexGridDesc{};
        const glm::vec2 xz = terrain::hex_cell_center(d, cell);
        const Ground ground = ground_at(*h, xz.x, xz.y, id, fn);
        return glm::vec3(xz.x, ground.terrain != nullptr ? ground.height : 0.0f, xz.y);
    };
}

}  // namespace engine::bindings
