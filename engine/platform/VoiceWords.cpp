#include "platform/VoiceWords.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>

namespace engine {
namespace {

constexpr std::size_t kWindow = 400;  // 25 ms
constexpr std::size_t kFft = 512;
constexpr std::size_t kBands = kVoiceBands;
constexpr float kLowHz = 100.0f, kHighHz = 7000.0f;
constexpr float kPreEmphasis = 0.97f;
constexpr int kOpenFrames = 2;  // loud frames in a row that begin a word

// The mean distance per step between two takes of a word by the same person is about this.
constexpr float kSameWord = 3.0f;
constexpr float kLoudnessWeight = 0.7f;
// What is this much quieter than the word's loudest band is noise: the same in a quiet and a noisy room.
constexpr float kFloor = 3e-4f;  // -35 dB
constexpr float kQuietest = -30.0f;  // dB under the word's peak
// How far the times of two words may drift apart, as a part of the longer one.
constexpr float kBand = 0.2f;

float mel(float hz) { return 1127.0f * std::log(1.0f + hz / 700.0f); }
float hz(float m) { return 700.0f * (std::exp(m / 1127.0f) - 1.0f); }

void fft(std::array<std::complex<float>, kFft>& a, const std::array<std::complex<float>, kFft / 2>& roots) {
    for (std::size_t i = 1, j = 0; i < kFft; ++i) {
        std::size_t bit = kFft >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (std::size_t len = 2; len <= kFft; len <<= 1) {
        for (std::size_t i = 0; i < kFft; i += len) {
            for (std::size_t k = 0; k < len / 2; ++k) {
                const auto u = a[i + k], v = a[i + k + len / 2] * roots[k * (kFft / len)];
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
        }
    }
}

float distance(const VoiceFrame& a, const VoiceFrame& b) {
    float sum = 0.0f;
    for (std::size_t c = 0; c + 1 < kVoiceFeatures; ++c) sum += (a[c] - b[c]) * (a[c] - b[c]);
    const float loud = (a.back() - b.back()) * kLoudnessWeight;
    return std::sqrt(sum + loud * loud);
}

int frames_of(float seconds) {
    return static_cast<int>(std::lround(seconds * static_cast<float>(kVoiceRate) / static_cast<float>(kVoiceHop)));
}

}  // namespace

struct VoiceListener::Tables {
    std::array<float, kWindow> hann;
    std::array<std::complex<float>, kFft / 2> roots;
    std::array<std::array<float, kFft / 2 + 1>, kBands> bands{};
    std::array<std::array<float, kBands>, kVoiceFeatures - 1> dct;

    Tables() {
        constexpr float pi = std::numbers::pi_v<float>;
        for (std::size_t i = 0; i < kWindow; ++i) {
            hann[i] = 0.5f - 0.5f * std::cos(2.0f * pi * static_cast<float>(i) / static_cast<float>(kWindow - 1));
        }
        for (std::size_t i = 0; i < kFft / 2; ++i) {
            roots[i] = std::polar(1.0f, -2.0f * pi * static_cast<float>(i) / static_cast<float>(kFft));
        }
        std::array<float, kBands + 2> edge;
        for (std::size_t i = 0; i < edge.size(); ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kBands + 1);
            edge[i] = hz(mel(kLowHz) + (mel(kHighHz) - mel(kLowHz)) * t);
        }
        for (std::size_t b = 0; b < kBands; ++b) {
            for (std::size_t k = 0; k <= kFft / 2; ++k) {
                const float f = static_cast<float>(k) * static_cast<float>(kVoiceRate) / static_cast<float>(kFft);
                const float up = (f - edge[b]) / (edge[b + 1] - edge[b]);
                const float down = (edge[b + 2] - f) / (edge[b + 2] - edge[b + 1]);
                bands[b][k] = std::max(0.0f, std::min(up, down));
            }
        }
        for (std::size_t c = 0; c < dct.size(); ++c) {
            // Liftered: the higher coefficients are smaller but tell words apart as well.
            const float n = static_cast<float>(c + 1);
            const float lifter = 1.0f + 6.0f * std::sin(pi * n / 22.0f);
            for (std::size_t b = 0; b < kBands; ++b) {
                dct[c][b] = std::sqrt(2.0f / static_cast<float>(kBands)) * lifter * 0.25f *
                            std::cos(pi * n * (static_cast<float>(b) + 0.5f) / static_cast<float>(kBands));
            }
        }
    }

    static const Tables& get() {
        static const Tables tables;
        return tables;
    }
};

VoiceListener::VoiceListener(const VoiceConfig& config)
    : config_(config), tables_(&Tables::get()), window_(kWindow, 0.0f) {}

void VoiceListener::feed(std::span<const float> samples, std::vector<VoiceWord>& out) {
    while (!samples.empty()) {
        const std::size_t n = std::min(samples.size(), kVoiceHop - filled_);
        std::move(window_.begin() + static_cast<std::ptrdiff_t>(n), window_.end(), window_.begin());
        std::copy_n(samples.begin(), n, window_.end() - static_cast<std::ptrdiff_t>(n));
        samples = samples.subspan(n);
        filled_ += n;
        if (filled_ == kVoiceHop) {
            filled_ = 0;
            frame(out);
        }
    }
}

void VoiceListener::frame(std::vector<VoiceWord>& out) {
    // The loudness, without the constant offset some microphones have.
    float mean = 0.0f, power = 0.0f;
    for (const float s : window_) mean += s;
    mean /= static_cast<float>(kWindow);
    for (const float s : window_) power += (s - mean) * (s - mean);
    const float db = 10.0f * std::log10(power / static_cast<float>(kWindow) + 1e-10f);

    if (!calibrated_) {
        noise_samples_.push_back(db);
        if (static_cast<int>(noise_samples_.size()) >= frames_of(config_.calibration)) {
            // Most of the time is silence even if somebody says something.
            const auto middle = noise_samples_.begin() + static_cast<std::ptrdiff_t>(noise_samples_.size() / 2);
            std::nth_element(noise_samples_.begin(), middle, noise_samples_.end());
            noise_db_ = *middle;
            noise_samples_.clear();
            calibrated_ = true;
        }
        return;
    }

    const float open = std::max(noise_db_ + config_.open_db, config_.min_open_db);
    const float close = open - (config_.open_db - config_.close_db);
    level_ = std::clamp((db - noise_db_) / 45.0f, 0.0f, 1.0f);

    // The spectrum in bands as wide as the ear's.
    std::array<std::complex<float>, kFft> x{};
    for (std::size_t i = 0; i < kWindow; ++i) {
        const float before = i > 0 ? window_[i - 1] : window_[0];
        x[i] = (window_[i] - kPreEmphasis * before) * tables_->hann[i];
    }
    fft(x, tables_->roots);
    std::array<float, kFft / 2 + 1> spectrum;
    for (std::size_t k = 0; k < spectrum.size(); ++k) spectrum[k] = std::norm(x[k]);
    BandFrame f;
    f.db = db;
    for (std::size_t b = 0; b < kVoiceBands; ++b) {
        f.bands[b] = 0.0f;
        for (std::size_t k = 0; k < spectrum.size(); ++k) f.bands[b] += spectrum[k] * tables_->bands[b][k];
    }

    if (!open_) {
        recent_.push_back(f);
        const auto keep = static_cast<std::size_t>(frames_of(config_.lead) + kOpenFrames);
        if (recent_.size() > keep) recent_.erase(recent_.begin());
        over_ = db > open ? over_ + 1 : 0;
        if (over_ >= kOpenFrames) {
            open_ = true;
            too_long_ = false;
            silent_ = 0;
            voiced_ = over_;
            word_ = recent_;
            recent_.clear();
        } else if (over_ == 0) {
            // Down at once, up slowly: a fan that starts must not count as talking for ever.
            const float follow = 1.0f / static_cast<float>(std::max(1, frames_of(config_.noise_follow)));
            noise_db_ += (db - noise_db_) * (db < noise_db_ ? 4.0f * follow : follow);
        }
        return;
    }

    if (db > close) {
        silent_ = 0;
        ++voiced_;
    } else {
        ++silent_;
    }
    if (!too_long_) word_.push_back(f);
    if (static_cast<int>(word_.size()) > frames_of(config_.longest + config_.lead + config_.end_silence)) {
        too_long_ = true;
        word_.clear();
    }
    // Noise that began and stays: after a few seconds it is the room's.
    if (too_long_) noise_db_ += (db - noise_db_) / static_cast<float>(std::max(1, frames_of(config_.noise_follow)));
    if (silent_ >= frames_of(config_.end_silence)) finish(out);
}

void VoiceListener::finish(std::vector<VoiceWord>& out) {
    open_ = false;
    over_ = 0;
    if (!too_long_ && voiced_ >= frames_of(config_.shortest)) {
        word_.resize(word_.size() - static_cast<std::size_t>(std::max(0, silent_ - 2)));
        if (word_.size() >= kVoiceMinFrames && word_.size() <= kVoiceMaxFrames) {
            out.push_back(features());
        }
    }
    too_long_ = false;
    word_.clear();
}

// The shape of each frame's spectrum in a few numbers, without what depends on the loudness, the microphone
// and the room.
VoiceWord VoiceListener::features() const {
    float loudest = 1e-12f, peak = -200.0f;
    for (const BandFrame& f : word_) {
        loudest = std::max(loudest, *std::max_element(f.bands.begin(), f.bands.end()));
        peak = std::max(peak, f.db);
    }
    VoiceWord word;
    word.frames.resize(word_.size());
    VoiceFrame mean{};
    for (std::size_t i = 0; i < word_.size(); ++i) {
        VoiceFrame& out = word.frames[i];
        out.fill(0.0f);
        for (std::size_t b = 0; b < kBands; ++b) {
            const float band = std::log(word_[i].bands[b] / loudest + kFloor);
            for (std::size_t c = 0; c + 1 < kVoiceFeatures; ++c) out[c] += tables_->dct[c][b] * band;
        }
        out.back() = std::max(word_[i].db - peak, kQuietest) * 0.1f;
        for (std::size_t c = 0; c + 1 < kVoiceFeatures; ++c) mean[c] += out[c] / static_cast<float>(word_.size());
    }
    for (VoiceFrame& f : word.frames) {
        for (std::size_t c = 0; c + 1 < kVoiceFeatures; ++c) f[c] -= mean[c];
    }
    return word;
}

float voice_difference(const VoiceWord& a, const VoiceWord& b) {
    constexpr float inf = std::numeric_limits<float>::infinity();
    const std::size_t n = a.frames.size(), m = b.frames.size();
    if (n == 0 || m == 0 || n > 2 * m || m > 2 * n) return inf;
    // Dynamic time warping, near the straight way from start to end. A diagonal step counts twice, so
    // every way has the same length n + m.
    const float slope = static_cast<float>(m) / static_cast<float>(n);
    const float band = std::max(4.0f, kBand * static_cast<float>(std::max(n, m)));
    std::vector<float> before(m + 1, inf), now(m + 1, inf);
    before[0] = 0.0f;
    for (std::size_t i = 1; i <= n; ++i) {
        std::fill(now.begin(), now.end(), inf);
        const float centre = static_cast<float>(i) * slope;
        const auto first = static_cast<std::size_t>(std::max(1.0f, std::floor(centre - band)));
        const auto last = std::min(m, static_cast<std::size_t>(std::ceil(centre + band)));
        for (std::size_t j = first; j <= last; ++j) {
            const float d = distance(a.frames[i - 1], b.frames[j - 1]);
            now[j] = std::min({before[j] + d, now[j - 1] + d, before[j - 1] + 2.0f * d});
        }
        std::swap(before, now);
    }
    return before[m] / static_cast<float>(n + m) / kSameWord;
}

VoiceMatch recognize_word(const VoiceWord& word, const VoiceActions& actions, const VoiceConfig& config) {
    VoiceMatch match;
    match.difference = std::numeric_limits<float>::infinity();
    float second = match.difference;
    for (std::size_t a = 0; a < kVoiceActionCount; ++a) {
        float nearest = std::numeric_limits<float>::infinity();
        for (const VoiceWord& take : actions[a]) nearest = std::min(nearest, voice_difference(word, take));
        if (nearest < match.difference) {
            second = match.difference;
            match.difference = nearest;
            match.nearest = static_cast<VoiceAction>(a);
        } else {
            second = std::min(second, nearest);
        }
    }
    if (match.nearest == VoiceAction::Count) return match;
    // A player whose recordings vary more is allowed to vary more.
    const std::vector<VoiceWord>& takes = actions[static_cast<std::size_t>(match.nearest)];
    float spread = 0.0f;
    for (std::size_t i = 0; i < takes.size(); ++i) {
        for (std::size_t j = i + 1; j < takes.size(); ++j) {
            const float d = voice_difference(takes[i], takes[j]);
            if (std::isfinite(d)) spread = std::max(spread, d);
        }
    }
    const float limit = std::min(config.accept_most, std::max(config.accept, spread * config.accept_spread));
    if (match.difference <= limit && second >= match.difference * config.margin) match.action = match.nearest;
    return match;
}

}  // namespace engine
