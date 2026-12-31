// Fog cover (README "Fog cover" in engine/rendering; simulation/FogCover.h): a dense, lit mist
// the volumetric fog lays where a world grid of 0..1 values says, up to a height. For a fog of
// war or a valley full of cloud. Values outside the grid are those of its nearest edge. Needs
// the volumetric fog (on unless the overlay or ENGINE_FOG=0 turns it off).
//
// fog.*:
//   fog.set_cover{ x =, z =, cell =, width =, depth =, values = {...},   the grid (x, z: world
//                  top =, softness =, density =, color =, anisotropy =,   position of the first
//                  edge =, drift =, fade = }                             value; cell: metres
//                                                    between values, or {x, z}); values row by row,
//                                                    x fastest, 0..1. Optional: top (40 m),
//                                                    softness (12 m), density (0.12 /m), color
//                                                    ({0.78, 0.80, 0.82}), anisotropy (0.2),
//                                                    edge (3 m), drift (1.5 m/s), fade (1.5 s
//                                                    from what is shown now; 0 = at once).
//                                                    At most 65536 values.
//   fog.clear_cover([fade])                          fades it out (default 1.5 s)
//   fog.cover() -> table or nil                      x, z, cell_x, cell_z, width, depth, top,
//                                                    softness, density, edge, drift, anisotropy,
//                                                    fading; nil when there is none

#include <cmath>
#include <format>
#include <string>
#include <vector>

#include "scripting/bindings/Bindings.h"

namespace engine::bindings {
namespace {

fogcover::FogCover& cover(ScriptHost::Impl* h, const char* fn) {
    if (h->context.fog_cover == nullptr) throw sol::error(std::format("{}: no scene is running", fn));
    return *h->context.fog_cover;
}

double number(const sol::table& t, const char* key, double fallback, const char* fn, double lo, double hi) {
    const sol::object o = t[key];
    if (!o.valid() || o.get_type() == sol::type::lua_nil) return fallback;
    if (o.get_type() != sol::type::number) throw sol::error(std::format("{}: {} must be a number", fn, key));
    const double d = o.as<double>();
    if (!std::isfinite(d) || d < lo || d > hi) {
        throw sol::error(std::format("{}: {} = {} must be between {} and {}", fn, key, d, lo, hi));
    }
    return d;
}

std::uint32_t count(const sol::table& t, const char* key, const char* fn) {
    const double d = number(t, key, -1.0, fn, -1.0, fogcover::kMaxValues);
    if (d < 2.0 || d != std::floor(d)) throw sol::error(std::format("{}: {} must be a whole number of at least 2", fn, key));
    return static_cast<std::uint32_t>(d);
}

}  // namespace

void bind_fog(ScriptHost::Impl& host) {
    ScriptHost::Impl* h = &host;
    sol::table f = host.lua.create_named_table("fog");

    f["set_cover"] = [h](const sol::table& t) {
        constexpr const char* fn = "fog.set_cover{...}";
        static constexpr const char* kKeys[] = {"x", "z", "cell", "width", "depth", "values", "top", "softness",
                                                "density", "color", "anisotropy", "edge", "drift", "fade"};
        for (const auto& [k, v] : t) {
            const std::string key = k.get_type() == sol::type::string ? k.as<std::string>() : std::string();
            bool known = false;
            for (const char* kk : kKeys) known = known || key == kk;
            if (!known) {
                throw sol::error(std::format("{}: unknown field '{}'; expected x, z, cell, width, depth, values, top, "
                                             "softness, density, color, anisotropy, edge, drift, fade",
                                             fn, key));
            }
        }
        fogcover::Desc d;
        constexpr double kBig = 1e7;
        d.corner = glm::vec2(static_cast<float>(number(t, "x", 0.0, fn, -kBig, kBig)),
                             static_cast<float>(number(t, "z", 0.0, fn, -kBig, kBig)));
        const sol::object cell = t["cell"];
        if (cell.get_type() == sol::type::table) {
            const sol::table c = cell.as<sol::table>();
            const sol::object cx = c[1], cz = c[2];
            if (c.size() != 2 || cx.get_type() != sol::type::number || cz.get_type() != sol::type::number) {
                throw sol::error(std::format("{}: cell must be a number or {{x, z}}", fn));
            }
            d.cell = glm::vec2(static_cast<float>(cx.as<double>()), static_cast<float>(cz.as<double>()));
        } else {
            d.cell = glm::vec2(static_cast<float>(number(t, "cell", 2.0, fn, 1e-3, 1e5)));
        }
        if (!(d.cell.x > 0.0f && d.cell.y > 0.0f) || !std::isfinite(d.cell.x + d.cell.y)) {
            throw sol::error(std::format("{}: cell sizes must be above 0", fn));
        }
        d.width = count(t, "width", fn);
        d.depth = count(t, "depth", fn);
        if (std::uint64_t{d.width} * d.depth > fogcover::kMaxValues) {
            throw sol::error(std::format("{}: {} x {} values is more than {}", fn, d.width, d.depth, fogcover::kMaxValues));
        }
        d.top = static_cast<float>(number(t, "top", d.top, fn, -kBig, kBig));
        d.softness = static_cast<float>(number(t, "softness", d.softness, fn, 0.0, 1e4));
        d.density = static_cast<float>(number(t, "density", d.density, fn, 0.0, 10.0));
        d.anisotropy = static_cast<float>(number(t, "anisotropy", d.anisotropy, fn, -0.95, 0.95));
        d.edge = static_cast<float>(number(t, "edge", d.edge, fn, 0.0, 1e4));
        d.drift = static_cast<float>(number(t, "drift", d.drift, fn, -1e3, 1e3));
        const float fade = static_cast<float>(number(t, "fade", 1.5, fn, 0.0, 3600.0));
        if (const sol::object c = t["color"]; c.valid() && c.get_type() != sol::type::lua_nil) {
            glm::vec3 col(1.0f);
            if (c.is<glm::vec3>()) {
                col = c.as<glm::vec3>();
            } else if (c.get_type() == sol::type::table && c.as<sol::table>().size() == 3) {
                const sol::table ct = c.as<sol::table>();
                for (int i = 0; i < 3; ++i) {
                    const sol::object x = ct[i + 1];
                    if (x.get_type() != sol::type::number) throw sol::error(std::format("{}: color must hold numbers", fn));
                    col[i] = static_cast<float>(x.as<double>());
                }
            } else {
                throw sol::error(std::format("{}: color must be a vec3 or {{r, g, b}}", fn));
            }
            if (!(col.x >= 0.0f && col.y >= 0.0f && col.z >= 0.0f && col.x <= 1.0f && col.y <= 1.0f && col.z <= 1.0f)) {
                throw sol::error(std::format("{}: color components must be between 0 and 1", fn));
            }
            d.color = col;
        }
        const sol::object vo = t["values"];
        if (vo.get_type() != sol::type::table) throw sol::error(std::format("{}: values must be a table of numbers", fn));
        const sol::table v = vo.as<sol::table>();
        const std::size_t n = std::size_t{d.width} * d.depth;
        if (v.size() != n) {
            throw sol::error(std::format("{}: values must hold width x depth = {} numbers, got {}", fn, n, v.size()));
        }
        std::vector<float> values(n);
        for (std::size_t i = 0; i < n; ++i) {
            const sol::object x = v.raw_get<sol::object>(i + 1);
            if (x.get_type() != sol::type::number) throw sol::error(std::format("{}: values[{}] is not a number", fn, i + 1));
            const double dv = x.as<double>();
            if (!(dv >= 0.0 && dv <= 1.0)) {
                throw sol::error(std::format("{}: values[{}] = {} must be between 0 and 1", fn, i + 1, dv));
            }
            values[i] = static_cast<float>(dv);
        }
        std::string error;
        if (!cover(h, fn).set(d, values, fade, error)) throw sol::error(std::format("{}: {}", fn, error));
    };
    f["clear_cover"] = [h](sol::optional<double> fade) {
        constexpr const char* fn = "fog.clear_cover([fade])";
        const double s = fade.value_or(1.5);
        if (!std::isfinite(s) || s < 0.0) throw sol::error(std::format("{}: fade must be 0 or more seconds", fn));
        cover(h, fn).clear(static_cast<float>(s));
    };
    f["cover"] = [h](sol::this_state ts) -> sol::object {
        sol::state_view lua(ts);
        const fogcover::FogCover& c = cover(h, "fog.cover()");
        if (!c.active()) return sol::make_object(lua, sol::lua_nil);
        const fogcover::Desc& d = c.desc();
        sol::table t = lua.create_table();
        t["x"] = d.corner.x;
        t["z"] = d.corner.y;
        t["cell_x"] = d.cell.x;
        t["cell_z"] = d.cell.y;
        t["width"] = d.width;
        t["depth"] = d.depth;
        t["top"] = d.top;
        t["softness"] = d.softness;
        t["density"] = d.density;
        t["anisotropy"] = d.anisotropy;
        t["edge"] = d.edge;
        t["drift"] = d.drift;
        t["fading"] = c.fading();
        return t;
    };
}

}  // namespace engine::bindings
