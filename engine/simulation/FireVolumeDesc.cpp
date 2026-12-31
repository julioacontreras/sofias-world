#include "simulation/FireVolumeDesc.h"

#include <array>

namespace engine::firevol {
namespace {

// A campfire: a disc of fuel that keeps burning, licking flames and a thin smoke trail.
FireVolumeDesc campfire() {
    FireVolumeDesc d;
    d.name = "campfire";
    d.size = {2.0f, 4.0f, 2.0f};
    d.resolution = 64;
    SourceDesc& s = d.sources[0];
    s.shape = SourceShape::Sphere;
    s.position = {0.0f, 0.15f, 0.0f};
    s.radius = 0.35f;
    s.fuel = 3.0f;
    s.temperature = 900.0f;
    s.velocity = {0.0f, 0.6f, 0.0f};
    d.source_count = 1;
    d.burn_rate = 2.5f;
    d.heat_per_fuel = 1300.0f;
    d.smoke_per_fuel = 0.4f;
    d.cooling = 2.2f;
    d.vorticity = 0.6f;
    d.light_intensity = 50.0f;
    d.light_radius = 8.0f;
    return d;
}

// An explosion: a ball of fuel and heat that bursts outward, burns in a rolling fireball and
// leaves a mushroom of black smoke; then it smoulders for a while (a weak source near the ground).
FireVolumeDesc explosion() {
    FireVolumeDesc d;
    d.name = "explosion";
    d.size = {9.0f, 12.0f, 9.0f};
    d.resolution = 72;
    {
        SourceDesc& s = d.sources[0];
        s.shape = SourceShape::Sphere;
        s.position = {0.0f, 0.9f, 0.0f};
        s.radius = 1.1f;
        s.burst_fuel = 1.0f;
        s.burst_temperature = 1400.0f;
        s.burst_smoke = 0.3f;
        s.burst_impulse = 9.0f;
    }
    {
        SourceDesc& s = d.sources[1];  // what keeps burning on the ground
        s.shape = SourceShape::Sphere;
        s.position = {0.0f, 0.2f, 0.0f};
        s.radius = 0.7f;
        s.fuel = 1.2f;
        s.temperature = 700.0f;
        s.duration = 8.0f;
    }
    d.source_count = 2;
    d.burn_rate = 1.4f;
    d.heat_per_fuel = 1500.0f;
    d.smoke_per_fuel = 4.0f;
    d.expansion = 0.8f;
    d.buoyancy_temperature = 0.007f;
    d.buoyancy_smoke = 0.08f;
    d.cooling = 1.1f;
    d.smoke_dissipation = 0.06f;
    d.vorticity = 0.8f;
    d.light_intensity = 1500.0f;
    d.light_radius = 22.0f;
    d.lifetime = 14.0f;
    return d;
}

// A burning pile: low flames and a tall column of black smoke.
FireVolumeDesc smoulder() {
    FireVolumeDesc d;
    d.name = "smoulder";
    d.size = {3.0f, 8.0f, 3.0f};
    d.resolution = 64;
    SourceDesc& s = d.sources[0];
    s.shape = SourceShape::Disc;
    s.position = {0.0f, 0.1f, 0.0f};
    s.radius = 0.7f;
    s.fuel = 2.0f;
    s.temperature = 700.0f;
    s.smoke = 0.6f;
    s.velocity = {0.0f, 0.4f, 0.0f};
    d.source_count = 1;
    d.burn_rate = 1.5f;
    d.heat_per_fuel = 1100.0f;
    d.smoke_per_fuel = 3.0f;
    d.cooling = 1.6f;
    d.smoke_dissipation = 0.04f;
    d.vorticity = 0.5f;
    d.light_intensity = 80.0f;
    d.light_radius = 9.0f;
    return d;
}

// Smoke from a chimney: no flame, warm smoke that rises and drifts with the wind.
FireVolumeDesc chimney() {
    FireVolumeDesc d;
    d.name = "chimney";
    d.size = {3.0f, 8.0f, 3.0f};
    d.resolution = 48;
    SourceDesc& s = d.sources[0];
    s.shape = SourceShape::Sphere;
    s.position = {0.0f, 0.3f, 0.0f};
    s.radius = 0.25f;
    s.smoke = 3.0f;
    s.temperature = 200.0f;
    s.velocity = {0.0f, 1.2f, 0.0f};
    d.source_count = 1;
    d.ignition = 1.0e9f;  // nothing burns
    d.cooling = 0.5f;
    d.smoke_color = {0.25f, 0.25f, 0.26f};
    d.smoke_extinction = 3.0f;
    d.wind = 1.0f;
    d.light_intensity = 0.0f;
    return d;
}

// A nuclear mushroom cloud, seen from a kilometre or more away: a fireball that bursts and rises as
// a rolling cap, and a stem of dust and smoke drawn up from the ground under it. The box is closed
// so the smoke stays (the cap would otherwise leave through the top later on). Big cells (about
// 7 m), so heat lasts much longer than in the small presets and the smoke is thin per metre.
FireVolumeDesc mushroom() {
    FireVolumeDesc d;
    d.name = "mushroom";
    d.size = {900.0f, 850.0f, 900.0f};
    d.resolution = 128;
    d.open_sides = false;
    {
        SourceDesc& s = d.sources[0];  // the fireball
        s.shape = SourceShape::Sphere;
        s.position = {0.0f, 70.0f, 0.0f};
        s.radius = 75.0f;
        s.burst_fuel = 1.0f;
        s.burst_temperature = 1250.0f;
        s.burst_smoke = 0.3f;
        s.burst_impulse = 40.0f;
    }
    {
        SourceDesc& s = d.sources[1];  // the stem: dust and smoke drawn up from the ground
        s.shape = SourceShape::Disc;
        s.position = {0.0f, 4.0f, 0.0f};
        s.radius = 55.0f;
        s.smoke = 0.4f;
        s.temperature = 350.0f;
        s.velocity = {0.0f, 35.0f, 0.0f};
        s.duration = 25.0f;
    }
    d.source_count = 2;
    d.burn_rate = 1.5f;
    d.heat_per_fuel = 750.0f;
    d.smoke_per_fuel = 1.5f;
    d.expansion = 2.0f;
    d.buoyancy_temperature = 0.04f;
    d.buoyancy_smoke = 0.0f;
    d.cooling = 0.08f;
    d.smoke_dissipation = 0.004f;
    d.velocity_damping = 0.02f;
    d.vorticity = 5.0f;
    d.wind = 0.05f;
    d.smoke_color = {0.8f, 0.74f, 0.68f};
    d.smoke_extinction = 0.08f;
    d.multiple_scattering = 0.6f;
    d.detail = 0.7f;
    d.detail_size = 30.0f;
    d.fire_intensity = 10.0f;
    d.blackbody_scale = 3.0f;
    d.light_intensity = 1.0e6f;
    d.light_radius = 1000.0f;
    d.lifetime = 120.0f;
    d.fade_time = 60.0f;
    return d;
}

constexpr std::array<std::string_view, 5> kNames = {"campfire", "explosion", "smoulder", "chimney", "mushroom"};

}  // namespace

std::span<const std::string_view> builtin_fire_names() { return kNames; }

namespace {
constexpr float kBig = 1.0e9f;
constexpr std::array<FloatField, 25> kFloatFields = {{
    {"ignition", &FireVolumeDesc::ignition, 0.0f, kBig},
    {"burn_rate", &FireVolumeDesc::burn_rate, 0.0f, 100.0f},
    {"heat_per_fuel", &FireVolumeDesc::heat_per_fuel, 0.0f, 10000.0f},
    {"smoke_per_fuel", &FireVolumeDesc::smoke_per_fuel, 0.0f, 100.0f},
    {"expansion", &FireVolumeDesc::expansion, 0.0f, 20.0f},
    {"buoyancy_temperature", &FireVolumeDesc::buoyancy_temperature, 0.0f, 1.0f},
    {"buoyancy_smoke", &FireVolumeDesc::buoyancy_smoke, 0.0f, 10.0f},
    {"cooling", &FireVolumeDesc::cooling, 0.0f, 100.0f},
    {"smoke_dissipation", &FireVolumeDesc::smoke_dissipation, 0.0f, 100.0f},
    {"fuel_dissipation", &FireVolumeDesc::fuel_dissipation, 0.0f, 100.0f},
    {"velocity_damping", &FireVolumeDesc::velocity_damping, 0.0f, 100.0f},
    {"vorticity", &FireVolumeDesc::vorticity, 0.0f, 10.0f},
    {"wind", &FireVolumeDesc::wind, 0.0f, 100.0f},
    {"ambient_temperature", &FireVolumeDesc::ambient_temperature, 0.0f, 2000.0f},
    {"fire_intensity", &FireVolumeDesc::fire_intensity, 0.0f, 1000.0f},
    {"blackbody_scale", &FireVolumeDesc::blackbody_scale, 0.0f, 10.0f},
    {"smoke_extinction", &FireVolumeDesc::smoke_extinction, 0.0f, 1000.0f},
    {"fire_extinction", &FireVolumeDesc::fire_extinction, 0.0f, 1000.0f},
    {"multiple_scattering", &FireVolumeDesc::multiple_scattering, 0.0f, 4.0f},
    {"detail", &FireVolumeDesc::detail, 0.0f, 1.0f},
    {"detail_size", &FireVolumeDesc::detail_size, 0.01f, 1000.0f},
    {"light_intensity", &FireVolumeDesc::light_intensity, 0.0f, 1.0e6f},
    {"light_radius", &FireVolumeDesc::light_radius, 0.0f, 1000.0f},
    {"lifetime", &FireVolumeDesc::lifetime, 0.0f, 3600.0f},
    {"fade_time", &FireVolumeDesc::fade_time, 0.0f, 3600.0f},
}};
}  // namespace

std::span<const FloatField> float_fields() { return kFloatFields; }

const FloatField* find_float_field(std::string_view name) {
    for (const FloatField& f : float_fields()) {
        if (f.name == name) return &f;
    }
    return nullptr;
}

std::optional<FireVolumeDesc> builtin_fire(std::string_view name) {
    if (name == "campfire") return campfire();
    if (name == "explosion") return explosion();
    if (name == "smoulder") return smoulder();
    if (name == "chimney") return chimney();
    if (name == "mushroom") return mushroom();
    return std::nullopt;
}

}  // namespace engine::firevol
