#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>

#include "assets/GltfLoader.h"

using namespace engine;

TEST_CASE("generate_tangents: glTF UV convention gives a bitangent along -v", "[tangents]") {
    // A quad in the XY plane facing +Z. u grows with +X, v grows with -Y (glTF: v down
    // the image), so the normal map's +Y (green, image up) is world +Y.
    std::vector<MeshVertex> v(4);
    const glm::vec3 n(0.0f, 0.0f, 1.0f);
    v[0] = {{0, 0, 0}, n, glm::vec4(0.0f), {0, 1}};
    v[1] = {{1, 0, 0}, n, glm::vec4(0.0f), {1, 1}};
    v[2] = {{1, 1, 0}, n, glm::vec4(0.0f), {1, 0}};
    v[3] = {{0, 1, 0}, n, glm::vec4(0.0f), {0, 0}};
    std::vector<std::uint32_t> idx = {0, 1, 2, 0, 2, 3};
    REQUIRE(generate_tangents(v, idx, 0));
    REQUIRE(v.size() == 4);  // welded back
    for (const MeshVertex& m : v) {
        REQUIRE(m.tangent.x == Catch::Approx(1.0f).margin(1e-4));
        const glm::vec3 b = glm::cross(m.normal, glm::vec3(m.tangent)) * m.tangent.w;
        REQUIRE(b.y == Catch::Approx(1.0f).margin(1e-4));
    }
}

