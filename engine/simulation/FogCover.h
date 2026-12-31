#pragma once

// Fog cover (README "Fog cover"; Lua fog.set_cover): a dense, lit mist laid over parts of the
// world, for a strategy game's fog of war or a valley filled with cloud. A grid of 0..1 values
// over a world rectangle (x, z) says where it lies; the volumetric fog adds it to its medium
// below a height, with a drifting noise that breaks up its body and its edges. Values outside
// the rectangle are those of the nearest edge (the cover goes on past it).
//
// A new grid fades in from the one shown (smoothstep over `fade` seconds); clearing fades out.
// The values reach the renderer as bytes (0..255), four per 32-bit word.

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace engine::fogcover {

inline constexpr std::uint32_t kMaxValues = 65536;  // width x depth (a 64 KB buffer per frame)

struct Desc {
    glm::vec2 corner{0.0f};    // world x, z of the first value (its sample point)
    glm::vec2 cell{2.0f};      // metres between values along x and z
    std::uint32_t width = 0;   // values along x
    std::uint32_t depth = 0;   // values along z
    float top = 40.0f;         // world height (m) where the mist thins out
    float softness = 12.0f;    // m above and below `top` over which it thins
    float density = 0.12f;     // extinction (1/m) where the value is 1
    glm::vec3 color{0.78f, 0.80f, 0.82f};  // scattering albedo
    float anisotropy = 0.2f;   // Henyey-Greenstein g of the mist
    float edge = 3.0f;         // m the noise moves the edges (0 = the grid's own edges)
    float drift = 1.5f;        // m/s the noise drifts
};

class FogCover {
public:
    // Replaces the grid (values 0..1, row-major, x fastest). Checks the description and the
    // values; on error nothing changes. `fade` seconds from what is shown now (0 = at once).
    bool set(const Desc& desc, std::span<const float> values, float fade, std::string& error);
    // Fades the cover out over `fade` seconds; then it is off.
    void clear(float fade);
    // Advances the fade.
    void update(float dt);

    bool active() const { return active_; }
    bool fading() const { return fade_ < fade_time_; }
    const Desc& desc() const { return desc_; }
    // The values shown now, packed four bytes per word (the last word padded with zeros).
    std::span<const std::uint32_t> words() const { return words_; }
    // Changes when words() does.
    std::uint64_t version() const { return version_; }

private:
    void blend();

    Desc desc_;
    bool active_ = false;
    bool clearing_ = false;
    std::vector<float> from_, to_;  // fade endpoints
    std::vector<std::uint32_t> words_;
    float fade_ = 0.0f, fade_time_ = 0.0f;
    std::uint64_t version_ = 0;
};

}  // namespace engine::fogcover
