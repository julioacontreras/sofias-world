#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

#include "simulation/FireSolver.h"

using namespace engine::firevol;

namespace {

// A small closed or open box, no sources.
FireVolumeDesc small_box(bool open, std::uint32_t resolution = 24) {
    FireVolumeDesc d;
    d.size = {1.0f, 1.0f, 1.0f};
    d.resolution = resolution;
    d.open_sides = open;
    d.cooling = 0.0f;
    d.smoke_dissipation = 0.0f;
    d.velocity_damping = 0.0f;
    d.vorticity = 0.0f;
    d.wind = 0.0f;
    d.buoyancy_smoke = 0.0f;
    d.pressure_iterations = 60;
    return d;
}

float smoke_height(const FireSolver& s) {
    double w = 0.0, y = 0.0;
    const GridSize& g = s.grid();
    for (std::uint32_t z = 0; z < g.cells.z; ++z) {
        for (std::uint32_t j = 0; j < g.cells.y; ++j) {
            for (std::uint32_t x = 0; x < g.cells.x; ++x) {
                const float v = s.smoke()[s.index(x, j, z)];
                w += v;
                y += v * s.cell_center(x, j, z).y;
            }
        }
    }
    return w > 0.0 ? static_cast<float>(y / w) : 0.0f;
}

}  // namespace

TEST_CASE("Fire volume: grid size and origin follow the description", "[fire]") {
    FireVolumeDesc d;
    d.size = {4.0f, 8.0f, 2.0f};
    d.resolution = 64;
    const GridSize g = grid_size(d);
    CHECK(g.cell == 8.0f / 64.0f);
    CHECK(g.cells == glm::uvec3(32, 64, 16));
    CHECK(grid_origin(d) == glm::vec3(-2.0f, 0.0f, -1.0f));
    d.resolution = 4;  // clamped to the minimum
    CHECK(grid_size(d).cells.y == kMinResolution);
}

TEST_CASE("Fire volume: the projection removes the divergence", "[fire]") {
    for (bool open : {false, true}) {
        FireSolver s(small_box(open));
        // A smooth flow with sources and sinks (fire is smooth at the grid scale; a collocated grid
        // cannot see checkerboard divergence, so random noise is not a fair input).
        for (std::uint32_t z = 0; z < s.grid().cells.z; ++z) {
            for (std::uint32_t y = 0; y < s.grid().cells.y; ++y) {
                for (std::uint32_t x = 0; x < s.grid().cells.x; ++x) {
                    const glm::vec3 p = s.cell_center(x, y, z) * 6.2831853f;
                    s.velocity()[s.index(x, y, z)] = {std::sin(p.x) * std::cos(p.y), std::sin(p.y + 0.3f) * std::cos(p.z),
                                                      std::sin(p.z) * std::cos(p.x + 0.7f)};
                }
            }
        }
        const float before = s.divergence_rms();
        s.project();
        const float after = s.divergence_rms();
        INFO("open " << open << ": " << before << " -> " << after);
        CHECK(after < 0.35f * before);
    }
}

TEST_CASE("Fire volume: hot gas rises", "[fire]") {
    FireVolumeDesc d = small_box(true);
    d.size = {1.0f, 2.0f, 1.0f};
    d.resolution = 32;
    d.pressure_iterations = 20;
    FireSolver s(d);
    for (std::uint32_t z = 0; z < s.grid().cells.z; ++z) {
        for (std::uint32_t y = 0; y < s.grid().cells.y; ++y) {
            for (std::uint32_t x = 0; x < s.grid().cells.x; ++x) {
                const glm::vec3 p = s.cell_center(x, y, z);
                if (glm::length(p - glm::vec3(0.0f, 0.4f, 0.0f)) < 0.2f) {
                    s.temperature()[s.index(x, y, z)] = 800.0f;
                    s.smoke()[s.index(x, y, z)] = 1.0f;
                }
            }
        }
    }
    const float y0 = smoke_height(s);
    for (int i = 0; i < 30; ++i) s.step({});
    CHECK(smoke_height(s) > y0 + 0.15f);
    CHECK(s.heat_center().y > 0.4f);
}

TEST_CASE("Fire volume: a closed box keeps its smoke", "[fire]") {
    FireVolumeDesc d = small_box(false);
    d.buoyancy_temperature = 0.01f;
    d.vorticity = 0.4f;
    d.pressure_iterations = 24;
    FireSolver s(d);
    for (std::uint32_t z = 0; z < s.grid().cells.z; ++z) {
        for (std::uint32_t y = 0; y < s.grid().cells.y; ++y) {
            for (std::uint32_t x = 0; x < s.grid().cells.x; ++x) {
                const glm::vec3 p = s.cell_center(x, y, z);
                if (glm::length(p - glm::vec3(0.0f, 0.3f, 0.0f)) < 0.2f) {
                    s.smoke()[s.index(x, y, z)] = 1.0f;
                    s.temperature()[s.index(x, y, z)] = 500.0f;
                }
            }
        }
    }
    const float before = s.total_smoke();
    for (int i = 0; i < 40; ++i) s.step({});
    const float after = s.total_smoke();
    INFO(before << " -> " << after);
    // Semi-Lagrangian advection does not conserve exactly; it must stay close in a closed box.
    CHECK(std::abs(after - before) < 0.15f * before);
}

TEST_CASE("Fire volume: fuel burns into heat and smoke, and runs out", "[fire]") {
    FireVolumeDesc d = small_box(true);
    d.size = {1.0f, 2.0f, 1.0f};
    d.resolution = 24;
    d.pressure_iterations = 12;
    SourceDesc& src = d.sources[0];
    src.position = {0.0f, 0.4f, 0.0f};
    src.radius = 0.25f;
    src.burst_fuel = 1.0f;
    src.burst_temperature = 900.0f;
    d.source_count = 1;
    d.burn_rate = 2.0f;
    d.smoke_per_fuel = 2.0f;
    FireSolver s(d);
    s.ignite();
    s.step({});
    const float fuel0 = s.total_fuel();
    CHECK(fuel0 > 0.0f);
    CHECK(s.burn_rate_now() > 0.0f);
    CHECK(s.total_smoke() > 0.0f);
    CHECK(s.max_temperature() > 900.0f);  // burning added heat on top of the igniter
    for (int i = 0; i < 90; ++i) s.step({});
    CHECK(s.total_fuel() < 0.05f * fuel0);
    CHECK(s.burn_rate_now() < 0.05f);
}

TEST_CASE("Fire volume: continuous sources stop when extinguished or after their duration", "[fire]") {
    FireVolumeDesc d = small_box(true);
    d.resolution = 16;
    d.pressure_iterations = 8;
    SourceDesc& src = d.sources[0];
    src.position = {0.0f, 0.3f, 0.0f};
    src.radius = 0.25f;
    src.smoke = 5.0f;
    src.duration = 0.5f;
    d.source_count = 1;
    FireSolver s(d);
    s.ignite();
    for (int i = 0; i < 20; ++i) s.step({});  // 0.33 s
    const float mid = s.total_smoke();
    CHECK(mid > 0.0f);
    for (int i = 0; i < 20; ++i) s.step({});  // to 0.67 s: the source stopped at 0.5 s
    const float a = s.total_smoke();
    for (int i = 0; i < 10; ++i) s.step({});
    CHECK(s.total_smoke() <= a + 1e-3f);  // nothing added any more (it can leave by the top)

    FireSolver t(d);
    t.ignite();
    t.extinguish();
    for (int i = 0; i < 10; ++i) t.step({});
    CHECK(t.total_smoke() == 0.0f);
}

TEST_CASE("Fire volume: vorticity confinement keeps swirl", "[fire]") {
    auto swirl = [](float epsilon) {
        FireVolumeDesc d = small_box(false, 24);
        d.vorticity = epsilon;
        d.pressure_iterations = 20;
        FireSolver s(d);
        // A vortex ring of velocity around the y axis.
        for (std::uint32_t z = 0; z < s.grid().cells.z; ++z) {
            for (std::uint32_t y = 0; y < s.grid().cells.y; ++y) {
                for (std::uint32_t x = 0; x < s.grid().cells.x; ++x) {
                    const glm::vec3 p = s.cell_center(x, y, z) - glm::vec3(0.0f, 0.5f, 0.0f);
                    const float r = std::sqrt(p.x * p.x + p.z * p.z);
                    s.velocity()[s.index(x, y, z)] = glm::vec3(-p.z, 0.0f, p.x) * (2.0f * std::exp(-r * r / 0.05f));
                }
            }
        }
        for (int i = 0; i < 30; ++i) s.step({});
        double e = 0.0;
        for (const glm::vec3& v : s.velocity()) e += glm::dot(v, v);
        return e;
    };
    CHECK(swirl(1.0f) > 1.05 * swirl(0.0f));
}

TEST_CASE("Fire volume: a burst and a blast push the gas outward", "[fire]") {
    FireVolumeDesc d = small_box(true, 24);
    d.size = {2.0f, 2.0f, 2.0f};
    d.pressure_iterations = 12;
    SourceDesc& src = d.sources[0];
    src.position = {0.0f, 1.0f, 0.0f};
    src.radius = 0.5f;
    src.burst_smoke = 1.0f;
    src.burst_impulse = 4.0f;
    d.source_count = 1;
    FireSolver s(d);
    s.ignite();
    auto spread = [&]() {
        double w = 0.0, r = 0.0;
        for (std::uint32_t z = 0; z < s.grid().cells.z; ++z) {
            for (std::uint32_t y = 0; y < s.grid().cells.y; ++y) {
                for (std::uint32_t x = 0; x < s.grid().cells.x; ++x) {
                    const float v = s.smoke()[s.index(x, y, z)];
                    w += v;
                    r += v * glm::length(s.cell_center(x, y, z) - glm::vec3(0.0f, 1.0f, 0.0f));
                }
            }
        }
        return w > 0.0 ? r / w : 0.0;
    };
    s.step({});
    const double r0 = spread();
    for (int i = 0; i < 10; ++i) s.step({});
    CHECK(spread() > r0 * 1.15);

    // A blast from the side pushes the gas away from it.
    FireSolver b(small_box(true, 16));
    const Blast blast{{-0.5f, 0.5f, 0.0f}, 5.0f, 0.8f};
    StepInputs in;
    in.blasts = std::span<const Blast>(&blast, 1);
    b.step(in);
    const glm::vec3 v = b.velocity()[b.index(9, 8, 8)];
    CHECK(v.x > 0.1f);
}

TEST_CASE("Fire volume: obstacles are solid and give their velocity", "[fire]") {
    FireSolver s(small_box(true, 16));
    Obstacle o;
    o.position = {0.0f, 0.5f, 0.0f};
    o.type = ObstacleType::Box;
    o.size = {0.2f, 0.2f, 0.2f};
    o.velocity = {1.0f, 0.0f, 0.0f};
    StepInputs in;
    in.obstacles = std::span<const Obstacle>(&o, 1);
    s.step(in);
    const std::uint32_t c = s.index(8, 8, 8);
    CHECK(s.solid()[c] == 1);
    CHECK(s.velocity()[c] == glm::vec3(1.0f, 0.0f, 0.0f));
    CHECK(s.solid()[s.index(1, 1, 1)] == 0);
}

TEST_CASE("Fire volume: the same inputs give the same result", "[fire]") {
    const FireVolumeDesc d = *builtin_fire("campfire");
    FireVolumeDesc small = d;
    small.resolution = 24;
    FireSolver a(small), b(small);
    a.ignite();
    b.ignite();
    for (int i = 0; i < 20; ++i) {
        a.step({});
        b.step({});
    }
    CHECK(a.smoke() == b.smoke());
    CHECK(a.temperature() == b.temperature());
}

TEST_CASE("Fire volume: every built-in description burns or smokes", "[fire]") {
    for (std::string_view name : builtin_fire_names()) {
        INFO(name);
        auto d = builtin_fire(name);
        REQUIRE(d.has_value());
        CHECK(d->name == name);
        CHECK(d->source_count >= 1);
        CHECK(d->source_count <= kMaxSources);
        d->resolution = 20;  // quick
        d->pressure_iterations = 8;
        FireSolver s(*d);
        s.ignite();
        for (int i = 0; i < 30; ++i) s.step({});
        CHECK(s.visible());
        for (float v : s.temperature()) REQUIRE(std::isfinite(v));
    }
    CHECK_FALSE(builtin_fire("nope").has_value());
}

TEST_CASE("Fire volume: the mushroom rises and spreads its cap under the closed top", "[fire]") {
    auto d = builtin_fire("mushroom");
    REQUIRE(d.has_value());
    CHECK_FALSE(d->open_sides);
    CHECK(std::max({d->size.x, d->size.y, d->size.z}) <= kMaxSize);
    d->resolution = 24;  // quick: about 37 m cells
    d->pressure_iterations = 12;
    FireSolver s(*d);
    s.ignite();
    const GridSize& g = s.grid();
    // Smoke-weighted spread (distance from the axis) in the bottom and the top third.
    auto spread = [&](std::uint32_t j0, std::uint32_t j1) {
        double w = 0.0, r = 0.0;
        for (std::uint32_t z = 0; z < g.cells.z; ++z)
            for (std::uint32_t j = j0; j < j1; ++j)
                for (std::uint32_t x = 0; x < g.cells.x; ++x) {
                    const float v = s.smoke()[s.index(x, j, z)];
                    const glm::vec3 c = s.cell_center(x, j, z);
                    w += v;
                    r += v * std::hypot(c.x, c.z);
                }
        return w > 0.0 ? static_cast<float>(r / w) : 0.0f;
    };
    const float h0 = smoke_height(s);
    for (int i = 0; i < 60 * 20; ++i) s.step({});
    for (float v : s.temperature()) REQUIRE(std::isfinite(v));
    CHECK(smoke_height(s) > h0 + 200.0f);
    // The cap: the layer with the most smoke above the bottom third is high up and wider than the
    // stem near the ground.
    std::uint32_t cap = 0;
    double most = -1.0;
    for (std::uint32_t j = g.cells.y / 3; j < g.cells.y; ++j) {
        double w = 0.0;
        for (std::uint32_t z = 0; z < g.cells.z; ++z)
            for (std::uint32_t x = 0; x < g.cells.x; ++x) w += s.smoke()[s.index(x, j, z)];
        if (w > most) most = w, cap = j;
    }
    CHECK(s.cell_center(0, cap, 0).y > 300.0f);
    CHECK(spread(cap, cap + 1) > 1.3f * spread(1, 3));
}
