#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine {

// Recognizes a few spoken words by comparing them with the player's own recordings of them, so any
// language, word or sound works. No platform code and no clock: it runs on samples.
//
//   VoiceListener   cuts the microphone's sound into words
//   VoiceWord       a word as features (how its spectrum moves in time), never its sound
//   recognize_word  which action's recordings a word repeats, or none

inline constexpr int kVoiceRate = 16000;            // samples per second, mono
inline constexpr std::size_t kVoiceHop = 160;       // 10 ms: one frame of features
inline constexpr std::size_t kVoiceBands = 26;      // of the spectrum
inline constexpr std::size_t kVoiceFeatures = 13;   // 12 cepstral coefficients and the loudness

struct VoiceConfig {
    // Cutting words.
    float calibration = 1.5f;       // seconds of silence that measure the room's noise
    float open_db = 12.0f;          // over the noise: a word begins
    float close_db = 7.0f;          // over the noise: below this it is silent again
    float min_open_db = -55.0f;     // never more sensitive than this (dB of full scale)
    float end_silence = 0.2f;       // seconds of silence that end a word
    float lead = 0.05f;             // seconds kept before a word begins: soft consonants
    float shortest = 0.12f;         // seconds with voice; shorter is a knock
    float longest = 1.5f;           // longer is talking, not a word
    float noise_follow = 3.0f;      // seconds: how slowly the noise is followed while nobody speaks
    // Recognizing them, in voice_difference() units.
    float accept = 0.85f;           // at most this far from an action's nearest recording...
    float accept_spread = 1.1f;     // ...or this many times as far as its recordings are from each other,
    float accept_most = 1.15f;      // ...but never farther than this
    float margin = 1.12f;           // the next action must be this many times as far
};

using VoiceFrame = std::array<float, kVoiceFeatures>;

struct VoiceWord {
    std::vector<VoiceFrame> frames;  // one every 10 ms
};

// Frames a usable word can have (with its lead).
inline constexpr std::size_t kVoiceMinFrames = 8;
inline constexpr std::size_t kVoiceMaxFrames = 200;

// How different two words are, however fast or loud they are: 0 = equal, below 1 = probably the same word
// of the same person. Infinite if one is empty or more than twice as long as the other.
float voice_difference(const VoiceWord& a, const VoiceWord& b);

// What a player records words for.
enum class VoiceAction : std::uint8_t { WalkLeft, WalkRight, Run, Stop, Jump, Use, Again, Count };
inline constexpr std::size_t kVoiceActionCount = static_cast<std::size_t>(VoiceAction::Count);

// The recordings of every action's word; an action without any is never recognized.
using VoiceActions = std::array<std::vector<VoiceWord>, kVoiceActionCount>;

struct VoiceMatch {
    VoiceAction action = VoiceAction::Count;   // Count: none of them
    VoiceAction nearest = VoiceAction::Count;  // the nearest one, accepted or not
    float difference = 0.0f;                   // to the nearest
};
VoiceMatch recognize_word(const VoiceWord& word, const VoiceActions& actions, const VoiceConfig& config = {});

// Cuts sound into words. The first moment measures the noise of the room (calibrating()).
class VoiceListener {
public:
    explicit VoiceListener(const VoiceConfig& config = {});

    // Adds samples; a word that ends in them is appended to `out`.
    void feed(std::span<const float> samples, std::vector<VoiceWord>& out);

    bool calibrating() const { return !calibrated_; }
    bool speaking() const { return open_; }
    float level() const { return level_; }  // 0..1, for a meter: from the noise up to a loud voice

private:
    struct BandFrame {
        std::array<float, kVoiceBands> bands;  // energy
        float db;                              // loudness
    };
    struct Tables;
    void frame(std::vector<VoiceWord>& out);
    void finish(std::vector<VoiceWord>& out);
    VoiceWord features() const;  // of word_

    VoiceConfig config_;
    const Tables* tables_;
    std::vector<float> window_;             // the last 25 ms
    std::size_t filled_ = 0;                // new samples since the last frame
    std::vector<float> noise_samples_;      // dB, while calibrating
    bool calibrated_ = false;
    float noise_db_ = -60.0f;
    float level_ = 0.0f;
    bool open_ = false;
    bool too_long_ = false;                 // waits for silence after talking
    int over_ = 0;                          // frames in a row loud enough to begin
    int silent_ = 0;                        // frames in a row of silence
    int voiced_ = 0;                        // frames with voice in this word
    std::vector<BandFrame> recent_;         // the frames before a word, oldest first
    std::vector<BandFrame> word_;
};

}  // namespace engine
