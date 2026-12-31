#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <map>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "TempGameFolder.h"
#include "assets/ClusterLod.h"
#include "assets/GltfLoader.h"
#include "assets/MeshLod.h"

using namespace engine;

namespace {

// A UV sphere (welded except the seam) appended to `model` as one primitive.
void add_sphere(ModelData& model, std::uint32_t rings, std::uint32_t segments, glm::vec3 center, float radius) {
    const auto base = static_cast<std::uint32_t>(model.vertices.size());
    for (std::uint32_t r = 0; r <= rings; ++r) {
        const float v = static_cast<float>(r) / static_cast<float>(rings);
        const float phi = v * 3.14159265f;
        for (std::uint32_t s = 0; s <= segments; ++s) {
            const float u = static_cast<float>(s) / static_cast<float>(segments);
            const float theta = u * 6.2831853f;
            const glm::vec3 n(std::sin(phi) * std::cos(theta), std::cos(phi), std::sin(phi) * std::sin(theta));
            model.vertices.push_back(MeshVertex{center + n * radius, n, glm::vec4(1, 0, 0, 1), glm::vec2(u, v)});
        }
    }
    ModelPrimitive p;
    p.first_index = static_cast<std::uint32_t>(model.indices.size());
    for (std::uint32_t r = 0; r < rings; ++r) {
        for (std::uint32_t s = 0; s < segments; ++s) {
            const std::uint32_t a = base + r * (segments + 1) + s, b = a + segments + 1;
            model.indices.insert(model.indices.end(), {a, b, a + 1, a + 1, b, b + 1});
        }
    }
    p.index_count = static_cast<std::uint32_t>(model.indices.size()) - p.first_index;
    p.bounds_min = center - glm::vec3(radius);
    p.bounds_max = center + glm::vec3(radius);
    p.lods[0] = ModelLod{p.first_index, p.index_count, 0.0f};
    model.primitives.push_back(p);
}

using Tri = std::array<std::tuple<float, float, float>, 3>;

// Triangles as position triples, rotated so the smallest vertex comes first (order of
// vertices and triangles may change; the surface may not).
std::vector<Tri> triangles(const ModelData& m, std::uint32_t first, std::uint32_t count) {
    std::vector<Tri> out;
    for (std::uint32_t i = first; i < first + count; i += 3) {
        Tri t;
        for (int k = 0; k < 3; ++k) {
            const glm::vec3 p = m.vertices[m.indices[i + k]].position;
            t[k] = {p.x, p.y, p.z};
        }
        while (!(t[0] <= t[1] && t[0] <= t[2])) std::rotate(t.begin(), t.begin() + 1, t.end());
        out.push_back(t);
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace

TEST_CASE("generated LODs are coarser, their errors grow, and LOD 0 keeps its surface", "[assets][lod]") {
    ModelData model;
    add_sphere(model, 32, 64, glm::vec3(0.0f), 1.0f);
    add_sphere(model, 3, 4, glm::vec3(5.0f, 0.0f, 0.0f), 1.0f);  // too small for LODs
    const ModelData original = model;
    const LodStats stats = generate_model_lods(model, LodOptions{}, nullptr);

    REQUIRE(stats.primitives_with_lods == 1);
    const ModelPrimitive& p = model.primitives[0];
    REQUIRE(p.lod_count >= 3);
    REQUIRE(p.lods[0].first_index == p.first_index);
    REQUIRE(p.lods[0].index_count == p.index_count);
    for (std::uint32_t l = 1; l < p.lod_count; ++l) {
        REQUIRE(p.lods[l].index_count % 3 == 0);
        REQUIRE(static_cast<float>(p.lods[l].index_count) <= 0.8f * static_cast<float>(p.lods[l - 1].index_count));
        REQUIRE(p.lods[l].error >= p.lods[l - 1].error);
        REQUIRE(p.lods[l].error > 0.0f);
        REQUIRE(p.lods[l].error < 0.2f);  // a few percent of the radius, not a collapse
        REQUIRE(p.lods[l].first_index + p.lods[l].index_count <= model.indices.size());
    }
    // Every index of every level stays inside the primitive's own vertex range.
    std::uint32_t vmin = ~0u, vmax = 0;
    for (std::uint32_t i = 0; i < original.primitives[0].index_count; ++i) {
        vmin = std::min(vmin, original.indices[i]);
        vmax = std::max(vmax, original.indices[i]);
    }
    for (std::uint32_t l = 0; l < p.lod_count; ++l) {
        for (std::uint32_t i = p.lods[l].first_index; i < p.lods[l].first_index + p.lods[l].index_count; ++i) {
            REQUIRE(model.indices[i] >= vmin);
            REQUIRE(model.indices[i] <= vmax);
        }
    }
    // Reordering (vertex cache, vertex fetch) keeps LOD 0's triangles.
    REQUIRE(triangles(model, p.first_index, p.index_count) ==
            triangles(original, original.primitives[0].first_index, original.primitives[0].index_count));
    // The small primitive is untouched apart from its order.
    REQUIRE(model.primitives[1].lod_count == 1);
    REQUIRE(triangles(model, model.primitives[1].first_index, model.primitives[1].index_count) ==
            triangles(original, original.primitives[1].first_index, original.primitives[1].index_count));
    REQUIRE(model.vertices.size() == original.vertices.size());
}

TEST_CASE("LOD generation in parallel gives the same result as serial", "[assets][lod]") {
    ModelData a;
    for (int i = 0; i < 6; ++i) add_sphere(a, 16 + i * 4, 32, glm::vec3(static_cast<float>(i) * 3.0f, 0, 0), 1.0f);
    ModelData b = a;
    generate_model_lods(a, LodOptions{}, nullptr);
    generate_model_lods(b, LodOptions{}, [](std::uint32_t count, const std::function<void(std::uint32_t)>& body) {
        for (std::uint32_t i = count; i-- > 0;) body(i);  // another order
    });
    REQUIRE(a.indices == b.indices);
    for (std::size_t i = 0; i < a.primitives.size(); ++i) {
        REQUIRE(a.primitives[i].lod_count == b.primitives[i].lod_count);
    }
}

// ---- Hair cards (ModelMaterial::hair) ------------------------------------------------------------

namespace {

constexpr std::uint32_t kGrid = 32;  // quads per side of the test mesh

// The vertex positions and indices of a bumpy grid of 2 * kGrid^2 triangles, as a glTF buffer.
std::string grid_buffer() {
    std::vector<float> positions, normals;
    std::vector<std::uint32_t> indices;
    for (std::uint32_t y = 0; y <= kGrid; ++y) {
        for (std::uint32_t x = 0; x <= kGrid; ++x) {
            const float fx = static_cast<float>(x) / kGrid, fy = static_cast<float>(y) / kGrid;
            positions.insert(positions.end(), {fx, fy, 0.02f * std::sin(fx * 6.0f) * std::sin(fy * 6.0f)});
            normals.insert(normals.end(), {0.0f, 0.0f, 1.0f});
        }
    }
    for (std::uint32_t y = 0; y < kGrid; ++y) {
        for (std::uint32_t x = 0; x < kGrid; ++x) {
            const std::uint32_t a = y * (kGrid + 1) + x, b = a + kGrid + 1;
            indices.insert(indices.end(), {a, a + 1, b, a + 1, b + 1, b});
        }
    }
    std::string bytes(reinterpret_cast<const char*>(positions.data()), positions.size() * sizeof(float));
    bytes.append(reinterpret_cast<const char*>(normals.data()), normals.size() * sizeof(float));
    bytes.append(reinterpret_cast<const char*>(indices.data()), indices.size() * sizeof(std::uint32_t));
    return bytes;
}

// A file with one mesh: a primitive with the grid above per material. `uri`: the buffer's file, or
// empty for the binary chunk of a .glb.
std::string grid_gltf(const std::vector<std::string>& materials, std::string_view uri) {
    const std::size_t vertices = (kGrid + 1) * (kGrid + 1), indices = kGrid * kGrid * 6;
    std::string prims, mats;
    for (std::size_t i = 0; i < materials.size(); ++i) {
        prims += std::format(R"({}{{"attributes":{{"POSITION":0,"NORMAL":1}},"indices":2,"material":{}}})", i ? "," : "", i);
        mats += (i ? "," : "") + materials[i];
    }
    return std::format(
        R"({{"asset":{{"version":"2.0"}},"scene":0,"scenes":[{{"nodes":[0]}}],"nodes":[{{"mesh":0}}],)"
        R"("meshes":[{{"primitives":[{0}]}}],"materials":[{1}],"buffers":[{{{2}"byteLength":{3}}}],)"
        R"("bufferViews":[{{"buffer":0,"byteOffset":0,"byteLength":{4}}},{{"buffer":0,"byteOffset":{4},"byteLength":{4}}},)"
        R"({{"buffer":0,"byteOffset":{5},"byteLength":{6}}}],"accessors":[)"
        R"({{"bufferView":0,"componentType":5126,"count":{7},"type":"VEC3","min":[0,0,-0.02],"max":[1,1,0.02]}},)"
        R"({{"bufferView":1,"componentType":5126,"count":{7},"type":"VEC3"}},)"
        R"({{"bufferView":2,"componentType":5125,"count":{8},"type":"SCALAR"}}]}})",
        prims, mats, uri.empty() ? std::string() : std::format(R"("uri":"{}",)", uri), vertices * 24 + indices * 4,
        vertices * 12, vertices * 24, indices * 4, vertices, indices);
}

}  // namespace

TEST_CASE("glTF import: engine_hair marks a hair material; its values are checked", "[assets][hair]") {
    const std::vector<std::string> materials = {
        R"({"name":"hair","alphaMode":"MASK","extras":{"engine_hair":{"shift":0.1,"roughness2":0.7,"transmission":0.9}}})",
        R"({"name":"plain","extras":{"other":1}})",
        R"({"name":"high","extras":{"engine_hair":{"shift":9,"roughness2":5.5,"transmission":1e30}}})",
        R"({"name":"low","extras":{"engine_hair":{"shift":-9,"roughness2":-1,"transmission":-0.5}}})",
        R"({"name":"partial","extras":{"engine_hair":{"shift":"wide","roughness2":null,"transmission":0.25}}})",
        R"({"name":"defaults","extras":{"engine_hair":{}}})",
        R"({"name":"not an object","extras":{"engine_hair":true}})",
    };
    test::TempGameFolder game;
    game.write("grid.bin", grid_buffer());
    game.write("hair.gltf", grid_gltf(materials, "grid.bin"));
    GltfLoadOptions options;
    options.generate_lods = false;
    ModelData model;
    std::string error;
    REQUIRE(load_gltf_model(game.path() / "hair.gltf", options, model, error));
    REQUIRE(model.materials.size() == materials.size() + 1);  // and the default material

    const HairMaterial defaults;
    REQUIRE(model.materials[0].hair.has_value());
    CHECK(model.materials[0].hair->shift == Catch::Approx(0.1f));
    CHECK(model.materials[0].hair->roughness2 == Catch::Approx(0.7f));
    CHECK(model.materials[0].hair->transmission == Catch::Approx(0.9f));
    CHECK_FALSE(model.materials[1].hair.has_value());
    REQUIRE(model.materials[2].hair.has_value());
    CHECK(model.materials[2].hair->shift == 0.5f);
    CHECK(model.materials[2].hair->roughness2 == 1.0f);
    CHECK(model.materials[2].hair->transmission == 1.0f);
    REQUIRE(model.materials[3].hair.has_value());
    CHECK(model.materials[3].hair->shift == -0.5f);
    CHECK(model.materials[3].hair->roughness2 == 0.05f);
    CHECK(model.materials[3].hair->transmission == 0.0f);
    REQUIRE(model.materials[4].hair.has_value());
    CHECK(model.materials[4].hair->shift == defaults.shift);
    CHECK(model.materials[4].hair->roughness2 == defaults.roughness2);
    CHECK(model.materials[4].hair->transmission == Catch::Approx(0.25f));
    REQUIRE(model.materials[5].hair.has_value());
    CHECK(model.materials[5].hair->shift == defaults.shift);
    CHECK_FALSE(model.materials[6].hair.has_value());
    CHECK_FALSE(model.materials.back().hair.has_value());
}

TEST_CASE("hair cards get no levels of detail and no virtual geometry", "[assets][hair][lod]") {
    // As a .glb: the extras are read from its JSON chunk.
    std::string json = grid_gltf({R"({"name":"plain"})", R"({"name":"hair","extras":{"engine_hair":{}}})"}, "");
    json.resize((json.size() + 3) / 4 * 4, ' ');
    const std::string bin = grid_buffer();
    auto word = [](std::uint32_t v) {
        std::string s(4, '\0');
        std::memcpy(s.data(), &v, 4);
        return s;
    };
    const auto json_size = static_cast<std::uint32_t>(json.size()), bin_size = static_cast<std::uint32_t>(bin.size());
    test::TempGameFolder game;
    game.write("hair.glb", "glTF" + word(2) + word(28 + json_size + bin_size) + word(json_size) + "JSON" + json +
                               word(bin_size) + std::string("BIN\0", 4) + bin);
    ModelData model;
    std::string error;
    INFO(error);
    REQUIRE(load_gltf_model(game.path() / "hair.glb", GltfLoadOptions{}, model, error));
    REQUIRE(model.primitives.size() == 2);
    const ModelPrimitive& plain = model.primitives[0];
    const ModelPrimitive& hair = model.primitives[1];
    CHECK_FALSE(is_hair(model, plain));
    CHECK(is_hair(model, hair));
    CHECK(plain.lod_count > 1);  // the same mesh, simplified
    CHECK(hair.lod_count == 1);
    CHECK(hair.lods[0].first_index == hair.first_index);
    CHECK(hair.lods[0].index_count == kGrid * kGrid * 6);

    const VirtualGeometryOptions on{VirtualGeometryMode::On, 0};
    CHECK(virtual_primitive_eligible(model, 0, on));
    CHECK_FALSE(virtual_primitive_eligible(model, 1, on));
}
