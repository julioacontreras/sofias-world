#pragma once

// Made-up spoken words for the voice control tests: a buzz through two moving resonances, as vowels are.

#include <cmath>
#include <random>
#include <vector>

#include "platform/VoiceWords.h"

namespace engine::test {

struct Vowel {
    float f1, f2;
};
inline constexpr Vowel kA{800, 1300}, kI{300, 2300}, kU{320, 800}, kO{480, 900}, kE{450, 1900};

struct Speech {
    std::vector<float> samples;
    std::mt19937 random{7};
    float noise = 0.0005f;

    void add_noise(std::size_t from) {
        std::normal_distribution<float> g(0.0f, noise);
        for (std::size_t i = from; i < samples.size(); ++i) samples[i] += g(random);
    }
    Speech& silence(float seconds) {
        const std::size_t from = samples.size();
        samples.resize(from + static_cast<std::size_t>(seconds * kVoiceRate));
        add_noise(from);
        return *this;
    }
    // Glides through the vowels.
    Speech& say(const std::vector<Vowel>& word, float seconds = 0.4f, float loud = 0.2f, float pitch = 140.0f) {
        const std::size_t from = samples.size();
        const auto n = static_cast<std::size_t>(seconds * kVoiceRate);
        for (std::size_t i = 0; i < n; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(n);
            const float at = t * static_cast<float>(word.size() - 1);
            const std::size_t k = std::min(static_cast<std::size_t>(at), word.size() - 1);
            const Vowel a = word[k], b = word[std::min(k + 1, word.size() - 1)];
            const float f = at - static_cast<float>(k);
            const float f1 = a.f1 + (b.f1 - a.f1) * f, f2 = a.f2 + (b.f2 - a.f2) * f;
            float s = 0.0f;
            for (int h = 1; h * pitch < 4000.0f; ++h) {
                const float hz = static_cast<float>(h) * pitch;
                const auto peak = [&](float centre, float width) { return 1.0f / (1.0f + std::pow((hz - centre) / width, 2.0f)); };
                const float gain = peak(f1, 90.0f) + 0.6f * peak(f2, 120.0f) + 0.01f;
                s += gain * std::sin(6.2831853f * hz * static_cast<float>(i) / kVoiceRate);
            }
            samples.push_back(s * loud * 0.4f * std::min(1.0f, 12.0f * std::min(t, 1.0f - t)));
        }
        add_noise(from);
        return *this;
    }
};

inline std::vector<VoiceWord> words_of(const std::vector<float>& samples) {
    VoiceListener listener;
    std::vector<VoiceWord> out;
    listener.feed(samples, out);
    return out;
}

// One word on its own.
inline VoiceWord word_of(const std::vector<Vowel>& word, float seconds = 0.4f, float loud = 0.2f, float pitch = 140.0f,
                         float noise = 0.0005f) {
    Speech s;
    s.noise = noise;
    const auto words = words_of(s.silence(1.6f).say(word, seconds, loud, pitch).silence(0.4f).samples);
    return words.size() == 1 ? words[0] : VoiceWord{};
}

}  // namespace engine::test
