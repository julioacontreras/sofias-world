// Hex grid overlay on the GPU (README "Hex grid overlay"): a flat terrain drawn by the real
// renderer headless (no window), seen from straight above, with and without the grid. On a
// border the line's color shows, a filled cell takes its fill, an empty cell is unchanged.
// Skipped when no GPU device can be created. The screenshots stay in the temp folder
// (engine_hexgrid_test).

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "assets/Image.h"
#include "platform/Input.h"
#include "rendering/Renderer.h"
#include "simulation/HexGrid.h"
#include "simulation/TerrainHeightfield.h"

using namespace engine;

namespace {

constexpr std::uint32_t kWidth = 640, kHeight = 360;
constexpr float kCameraHeight = 30.0f;

ImageRgba8 load_png(const std::filesystem::path& png) {
    std::ifstream in(png, std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    ImageRgba8 img;
    std::string error;
    REQUIRE(decode_image_rgba8(std::as_bytes(std::span(bytes.data(), bytes.size())), img, error));
    return img;
}

// Mean color of a 3 x 3 block around the pixel that shows world point (x, 0, z).
glm::vec3 color_at(const ImageRgba8& img, const glm::mat4& view_proj, float x, float z) {
    const glm::vec4 clip = view_proj * glm::vec4(x, 0.0f, z, 1.0f);
    const glm::vec2 ndc = glm::vec2(clip) / clip.w;
    const int px = static_cast<int>((ndc.x * 0.5f + 0.5f) * static_cast<float>(img.width));
    const int py = static_cast<int>((0.5f - ndc.y * 0.5f) * static_cast<float>(img.height));
    glm::vec3 sum(0.0f);
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            const std::size_t i = (static_cast<std::size_t>(py + dy) * img.width + static_cast<std::size_t>(px + dx)) * 4;
            const std::vector<std::uint8_t>& p = img.mips[0];
            sum += glm::vec3(p[i], p[i + 1], p[i + 2]);
        }
    }
    return sum / 9.0f;
}

}  // namespace

TEST_CASE("hex grid: lines and fills on a terrain drawn by the renderer", "[rendering][hexgrid][gpu]") {
    RendererDesc desc;
    desc.shader_dir = ENGINE_SHADER_DIR;
    desc.offscreen_width = kWidth;
    desc.offscreen_height = kHeight;
    desc.offscreen_scale = 1.0f;
    desc.allow_screenshots = true;
    Renderer renderer;
    if (!renderer.init_headless(desc)) SKIP("no GPU device");
    struct Shutdown {
        Renderer& r;
        ~Shutdown() { r.shutdown(); }
    } shutdown{renderer};

    // A flat terrain 64 m across centred on the world origin.
    terrain::TerrainShape shape;
    shape.size = 64.0f;
    shape.resolution = 256;
    shape.height = 0.0f;
    std::string error;
    const auto heights = terrain::build_heightfield(shape, nullptr, error);
    INFO(error);
    REQUIRE(heights != nullptr);
    SceneRenderAssets assets;
    assets.terrain.enabled = true;
    assets.terrain.desc.shape = shape;
    assets.terrain.desc.casts_shadows = false;
    assets.terrain.origin = glm::vec3(-32.0f, 0.0f, -32.0f);
    assets.terrain.version = 1;
    assets.terrain.data = heights;
    REQUIRE(renderer.load_scene_assets(assets));

    // Straight down, +x to the right of the image.
    RenderWorld world;
    world.has_camera = true;
    const glm::mat4 view = glm::lookAt(glm::vec3(0.0f, kCameraHeight, 0.0f), glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f));
    world.camera.world = glm::inverse(view);
    const glm::mat4 proj = glm::perspective(world.camera.fov_y_radians, static_cast<float>(kWidth) / kHeight, 0.1f, 1000.0f);
    const glm::mat4 view_proj = proj * view;
    RenderLight sun;
    sun.type = RenderLightType::Directional;
    sun.direction = glm::normalize(glm::vec3(-0.3f, -1.0f, -0.2f));
    sun.intensity = 30000.0f;
    world.lights.push_back(sun);

    // Pointy cells of 4 m: cell (q, 0) is centred on x = 4 * sqrt(3) * q, z = 0; cells (0, 0)
    // and (1, 0) share the side at x = 2 * sqrt(3).
    terrain::HexGridDesc grid;
    grid.enabled = true;
    grid.size = 4.0f;
    grid.width = 0.6f;
    grid.color = glm::vec3(1.0f, 0.0f, 0.0f);
    grid.glow = 2.0f;
    const float pitch = 4.0f * std::sqrt(3.0f);
    std::unordered_map<std::uint32_t, glm::vec4> cells{{terrain::hex_key({0, 0}), glm::vec4(0.0f, 1.0f, 0.0f, 1.0f)}};

    Input input;
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "engine_hexgrid_test";
    std::filesystem::create_directories(dir);
    auto capture = [&](const RenderTerrainGrid& g, const char* name) {
        world.terrain_grids[0] = g;
        for (int f = 0; f < 90; ++f) renderer.render(world, input, 1.0f / 60.0f, 16.6f);  // terrain built, history settled
        renderer.request_screenshot(dir / name);
        renderer.render(world, input, 1.0f / 60.0f, 16.6f);
        REQUIRE(renderer.screenshot_saved());
        return load_png(dir / name);
    };
    const ImageRgba8 plain = capture(RenderTerrainGrid{}, "plain.png");
    const ImageRgba8 drawn =
        capture(RenderTerrainGrid{grid, std::make_shared<const terrain::HexCellTable>(terrain::build_hex_cell_table(cells))},
                "grid.png");

    const glm::vec3 ground = color_at(plain, view_proj, -pitch, 0.0f);
    INFO("ground " << ground.r << " " << ground.g << " " << ground.b);
    REQUIRE(ground.r + ground.g + ground.b > 30.0f);  // the terrain is drawn and lit

    // On the shared side: the line (red, brighter than the lit ground).
    const glm::vec3 line = color_at(drawn, view_proj, 0.5f * pitch, 0.0f);
    INFO("line " << line.r << " " << line.g << " " << line.b);
    CHECK(line.r > 150.0f);
    CHECK(line.r > 2.0f * line.g);
    CHECK(line.r > 2.0f * line.b);

    // Cell (0, 0)'s centre: filled green.
    const glm::vec3 filled = color_at(drawn, view_proj, 0.0f, 0.0f);
    INFO("filled " << filled.r << " " << filled.g << " " << filled.b);
    CHECK(filled.g > 1.5f * filled.r);
    CHECK(filled.g > 1.5f * filled.b);

    // Cell (-1, 0)'s centre: no fill and far from any line, as without the grid.
    const glm::vec3 empty = color_at(drawn, view_proj, -pitch, 0.0f);
    INFO("empty " << empty.r << " " << empty.g << " " << empty.b);
    CHECK(glm::all(glm::lessThan(glm::abs(empty - ground), glm::vec3(10.0f))));
}
