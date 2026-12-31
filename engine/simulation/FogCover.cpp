#include "simulation/FogCover.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace engine::fogcover {
namespace {

bool finite(const glm::vec2& v) { return std::isfinite(v.x) && std::isfinite(v.y); }

}  // namespace

bool FogCover::set(const Desc& d, std::span<const float> values, float fade, std::string& error) {
    if (d.width < 2 || d.depth < 2) {
        error = std::format("the grid needs at least 2 x 2 values, got {} x {}", d.width, d.depth);
        return false;
    }
    if (std::uint64_t{d.width} * d.depth > kMaxValues) {
        error = std::format("{} x {} values is more than {}", d.width, d.depth, kMaxValues);
        return false;
    }
    if (values.size() != std::size_t{d.width} * d.depth) {
        error = std::format("{} values for a {} x {} grid (need {})", values.size(), d.width, d.depth,
                            std::size_t{d.width} * d.depth);
        return false;
    }
    if (!finite(d.corner) || !finite(d.cell) || d.cell.x <= 0.0f || d.cell.y <= 0.0f) {
        error = "the corner must be finite and the cell size above 0";
        return false;
    }
    if (!std::isfinite(d.top) || !(d.softness >= 0.0f) || !(d.density >= 0.0f) || !(d.edge >= 0.0f) ||
        !std::isfinite(d.drift) || !(std::abs(d.anisotropy) < 1.0f) || !std::isfinite(d.softness) ||
        !std::isfinite(d.density) || !std::isfinite(d.edge)) {
        error = "top, softness, density, edge, drift and anisotropy must be finite (softness, density, edge >= 0, "
                "|anisotropy| < 1)";
        return false;
    }
    for (const float v : values) {
        if (!(v >= 0.0f && v <= 1.0f)) {
            error = "values must be numbers in [0, 1]";
            return false;
        }
    }
    // Fade from what is shown now; a grid of another shape (or none) starts from empty.
    const bool same = active_ && desc_.width == d.width && desc_.depth == d.depth;
    if (same) {
        const float t = fade_time_ > 0.0f ? std::clamp(fade_ / fade_time_, 0.0f, 1.0f) : 1.0f;
        const float s = t * t * (3.0f - 2.0f * t);
        for (std::size_t i = 0; i < from_.size(); ++i) from_[i] = from_[i] + (to_[i] - from_[i]) * s;
    } else {
        from_.assign(values.size(), 0.0f);
    }
    to_.assign(values.begin(), values.end());
    desc_ = d;
    active_ = true;
    clearing_ = false;
    fade_time_ = std::max(fade, 0.0f);
    fade_ = 0.0f;
    if (fade_time_ == 0.0f) from_ = to_;
    blend();
    return true;
}

void FogCover::clear(float fade) {
    if (!active_) return;
    const float t = fade_time_ > 0.0f ? std::clamp(fade_ / fade_time_, 0.0f, 1.0f) : 1.0f;
    const float s = t * t * (3.0f - 2.0f * t);
    for (std::size_t i = 0; i < from_.size(); ++i) from_[i] = from_[i] + (to_[i] - from_[i]) * s;
    std::fill(to_.begin(), to_.end(), 0.0f);
    clearing_ = true;
    fade_time_ = std::max(fade, 0.0f);
    fade_ = 0.0f;
    if (fade_time_ == 0.0f) {
        active_ = clearing_ = false;
        words_.clear();
        ++version_;
        return;
    }
    blend();
}

void FogCover::update(float dt) {
    if (!active_ || !fading()) return;
    fade_ = std::min(fade_ + std::max(dt, 0.0f), fade_time_);
    blend();
    if (!fading() && clearing_) {
        active_ = clearing_ = false;
        words_.clear();
        ++version_;
    }
}

void FogCover::blend() {
    const float t = fade_time_ > 0.0f ? std::clamp(fade_ / fade_time_, 0.0f, 1.0f) : 1.0f;
    const float s = t * t * (3.0f - 2.0f * t);
    words_.assign((to_.size() + 3) / 4, 0u);
    for (std::size_t i = 0; i < to_.size(); ++i) {
        const float v = from_[i] + (to_[i] - from_[i]) * s;
        const auto b = static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
        words_[i >> 2] |= b << ((i & 3u) * 8u);
    }
    ++version_;
}

}  // namespace engine::fogcover
