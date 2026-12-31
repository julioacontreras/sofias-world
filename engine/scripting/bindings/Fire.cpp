// Fire volumes (README "Fire volumes"): fire and smoke simulated as a fluid on a 3D grid and
// drawn as a volume. A volume is an entity with a `fire_volume` component; the grid stands on
// its position (x and z centred, the floor at the entity).
//
//   fire.presets() -> {string}       the built-in descriptions ("campfire", "explosion", ...)
//   fire.spawn(preset, where, [opts]) -> entity
//       preset  string: a built-in name.
//       where   vec3: a world position (the bottom centre of the grid).
//       opts    table, all keys optional:
//         size = vec3              the grid's box (m), each side 0.1..1000
//         resolution = integer     cells along the longest side (16..128)
//         intensity = number       multiplies the emission and the light. Default 1.
//         play = boolean           false: spawn unlit (start it with e:ignite()). Default true.
//         auto_destroy = boolean   destroy the entity when the fire is out and the smoke gone. Default true.
//         <field> = number         any number of the description (burn_rate, vorticity, lifetime,
//                                  fire_intensity, smoke_extinction, ...; README "Fire volumes")
//   fire.blast(center, speed, radius)  pushes the gas of every volume it reaches outward: `speed`
//                                      m/s at `center` (world), 0 at `radius` m. Next frame.
//   e:ignite()                  lights the volume again: its bursts fire, its sources run, its age restarts
//   e:extinguish()              the sources stop; the fire burns out and the smoke fades
//   e:fire_burning() -> bool    the sources run
//   e:fire_age() -> number      seconds since the last ignition
//   e:set_fire_intensity(x)     x >= 0
//   e:has_fire_volume() -> bool
// The entity methods are errors on an entity without a `fire_volume` component.

#include <cmath>
#include <format>
#include <memory>

#include <glm/glm.hpp>

#include "runtime/SceneFire.h"
#include "scripting/bindings/Bindings.h"

namespace engine::bindings {
namespace {

FireVolume& fire_volume(const LuaEntity& e, const char* method) {
    e.require_alive(method);
    FireVolume* f = e.scene->registry().try_get<FireVolume>(e.e);
    if (f == nullptr) {
        throw sol::error(std::format("entity:{}(): entity \"{}\" has no fire_volume component (create one with "
                                     "fire.spawn or a \"fire_volume\" entry in the scene file)",
                                     method, e.scene->id_of(e.e)));
    }
    return *f;
}

float checked(double v, const std::string& what, double min, double max) {
    if (!std::isfinite(v) || v < min || v > max) {
        throw sol::error(std::format("{} must be a number from {} to {}, got {}", what, min, max, v));
    }
    return static_cast<float>(v);
}

glm::vec3 finite3(const glm::vec3& v, const char* what) {
    if (!std::isfinite(v.x + v.y + v.z)) throw sol::error(std::format("{} must be finite", what));
    return v;
}

}  // namespace

void bind_fire(ScriptHost::Impl& host) {
    sol::table fire = host.lua.create_named_table("fire");
    Scene* s = host.scene;
    ScriptHost::Impl* h = &host;

    fire["presets"] = [](sol::this_state ts) {
        sol::state_view lua(ts);
        sol::table t = lua.create_table();
        int i = 1;
        for (std::string_view n : firevol::builtin_fire_names()) t[i++] = std::string(n);
        return t;
    };

    fire["spawn"] = [h, s](const std::string& preset, const glm::vec3& where, sol::optional<sol::table> opts) -> LuaEntity {
        constexpr const char* fn = "fire.spawn(preset, where, opts)";
        std::optional<firevol::FireVolumeDesc> base = firevol::builtin_fire(preset);
        if (!base) {
            std::string list;
            for (std::string_view n : firevol::builtin_fire_names()) list += std::format("{}\"{}\"", list.empty() ? "" : ", ", n);
            throw sol::error(std::format("{}: unknown preset \"{}\"; the presets are {}", fn, preset, list));
        }
        firevol::FireVolumeDesc d = std::move(*base);
        FireVolume fv;
        fv.preset = preset;
        fv.auto_destroy = true;
        if (opts) {
            for (const auto& [k, v] : *opts) {
                const std::string key = k.get_type() == sol::type::string ? k.as<std::string>() : std::string();
                const std::string what = "fire.spawn: opts." + key;
                const auto want_number = [&](double min, double max) {
                    if (v.get_type() != sol::type::number) throw sol::error(what + " must be a number");
                    return checked(v.as<double>(), what, min, max);
                };
                const auto want_bool = [&] {
                    if (v.get_type() != sol::type::boolean) throw sol::error(what + " must be true or false");
                    return v.as<bool>();
                };
                if (key == "size") {
                    if (!v.is<glm::vec3>()) throw sol::error(what + " must be a vec3");
                    const glm::vec3 size = v.as<glm::vec3>();
                    for (int a = 0; a < 3; ++a) checked(size[a], what, 0.1, firevol::kMaxSize);
                    d.size = size;
                } else if (key == "resolution") {
                    d.resolution = static_cast<std::uint32_t>(
                        want_number(firevol::kMinResolution, firevol::kMaxResolution));
                } else if (key == "intensity") {
                    fv.intensity = want_number(0.0, 1000.0);
                } else if (key == "play") {
                    fv.play_on_start = want_bool();
                } else if (key == "auto_destroy") {
                    fv.auto_destroy = want_bool();
                } else if (const firevol::FloatField* f = firevol::find_float_field(key)) {
                    d.*(f->member) = want_number(f->min, f->max);
                } else {
                    throw sol::error(std::format("fire.spawn: unknown option '{}'; expected size, resolution, intensity, "
                                                 "play, auto_destroy or a number of the description such as lifetime",
                                                 key));
                }
            }
        }
        fv.desc = std::make_shared<const firevol::FireVolumeDesc>(std::move(d));
        fv.playing = fv.play_on_start;
        const entt::entity e = s->create_entity();
        s->registry().get<Transform>(e).set_local(finite3(where, "fire.spawn: where"), glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
                                                  glm::vec3(1.0f));
        s->registry().emplace<FireVolume>(e, std::move(fv));
        if (h->context.on_spawned) h->context.on_spawned(e);
        return LuaEntity{s, e};
    };

    fire["blast"] = [h](const glm::vec3& center, double speed, double radius) {
        constexpr const char* fn = "fire.blast(center, speed, radius)";
        const float v = checked(speed, std::string(fn) + ": speed", -1000.0, 1000.0);
        const float r = checked(radius, std::string(fn) + ": radius", 0.01, 1000.0);
        if (h->context.fire != nullptr) h->context.fire->blast(finite3(center, "fire.blast: center"), v, r);
    };

    sol::table entity = host.lua["entity"];
    entity["has_fire_volume"] = [](const LuaEntity& e) {
        e.require_alive("has_fire_volume");
        return e.scene->registry().all_of<FireVolume>(e.e);
    };
    entity["ignite"] = [](const LuaEntity& e) {
        FireVolume& f = fire_volume(e, "ignite");
        f.playing = true;
        f.burning = true;
        ++f.ignite_generation;
        f.age = 0.0f;
        f.out_time = 0.0f;
    };
    entity["extinguish"] = [](const LuaEntity& e) {
        FireVolume& f = fire_volume(e, "extinguish");
        if (f.burning) f.out_time = 0.0f;
        f.burning = false;
    };
    entity["fire_burning"] = [](const LuaEntity& e) {
        const FireVolume& f = fire_volume(e, "fire_burning");
        return f.playing && f.burning;
    };
    entity["fire_age"] = [](const LuaEntity& e) { return fire_volume(e, "fire_age").age; };
    entity["set_fire_intensity"] = [](const LuaEntity& e, double x) {
        fire_volume(e, "set_fire_intensity").intensity = checked(x, "entity:set_fire_intensity(x): x", 0.0, 1000.0);
    };
}

}  // namespace engine::bindings
