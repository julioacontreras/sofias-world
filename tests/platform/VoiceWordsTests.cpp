#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <span>

#include "VoiceSounds.h"

using namespace engine;
using namespace engine::test;

namespace {

VoiceActions recordings() {
    VoiceActions actions;
    const auto record = [&](VoiceAction a, const std::vector<Vowel>& word) {
        for (const float s : {0.38f, 0.42f, 0.45f}) actions[static_cast<std::size_t>(a)].push_back(word_of(word, s));
    };
    record(VoiceAction::WalkLeft, {kI, kE, kA});
    record(VoiceAction::WalkRight, {kA, kU, kI});
    record(VoiceAction::Jump, {kO, kA});
    return actions;
}

}  // namespace

TEST_CASE("A word is recognized slower, quieter, higher and in noise", "[voice]") {
    const VoiceActions actions = recordings();
    const auto match = [&](const VoiceWord& w) {
        const VoiceMatch m = recognize_word(w, actions);
        INFO("difference " << m.difference << " to " << static_cast<int>(m.nearest));
        CHECK(m.action != VoiceAction::Count);
        return m.action;
    };
    REQUIRE(match(word_of({kI, kE, kA})) == VoiceAction::WalkLeft);
    REQUIRE(match(word_of({kI, kE, kA}, 0.6f)) == VoiceAction::WalkLeft);
    REQUIRE(match(word_of({kA, kU, kI}, 0.4f, 0.04f)) == VoiceAction::WalkRight);
    REQUIRE(match(word_of({kA, kU, kI}, 0.4f, 0.2f, 150.0f)) == VoiceAction::WalkRight);
    REQUIRE(match(word_of({kO, kA}, 0.4f, 0.2f, 140.0f, 0.002f)) == VoiceAction::Jump);
}

TEST_CASE("Another word is none of them", "[voice]") {
    const VoiceActions actions = recordings();
    REQUIRE(recognize_word(word_of({kU, kI, kU}), actions).action == VoiceAction::Count);
    REQUIRE(recognize_word(word_of({kE, kO, kI, kO}, 0.6f), actions).action == VoiceAction::Count);
    REQUIRE(recognize_word(word_of({kA, kI}), VoiceActions{}).action == VoiceAction::Count);
}

TEST_CASE("Two actions with the same word are not guessed", "[voice]") {
    VoiceActions actions;
    actions[0].push_back(word_of({kO, kA}, 0.40f));
    actions[1].push_back(word_of({kO, kA}, 0.41f));
    REQUIRE(recognize_word(word_of({kO, kA}, 0.45f), actions).action == VoiceAction::Count);
}

TEST_CASE("Sound is cut into words, in pieces of any size", "[voice]") {
    Speech s;
    s.silence(1.6f).say({kA, kI}).silence(0.5f).say({kO, kA}, 0.3f).silence(0.5f);
    REQUIRE(words_of(s.samples).size() == 2);

    VoiceListener listener;
    std::vector<VoiceWord> out;
    REQUIRE(listener.calibrating());
    std::span<const float> rest(s.samples);
    for (std::size_t n = 1; !rest.empty(); n = n * 7 % 997 + 1) {
        listener.feed(rest.first(std::min(n, rest.size())), out);
        rest = rest.subspan(std::min(n, rest.size()));
    }
    REQUIRE_FALSE(listener.calibrating());
    REQUIRE(out.size() == 2);
    REQUIRE(voice_difference(out[0], words_of(s.samples)[0]) == 0.0f);
}

TEST_CASE("Knocks, talking and silence are no words", "[voice]") {
    Speech knock;
    REQUIRE(words_of(knock.silence(1.6f).say({kA, kA}, 0.05f, 0.5f).silence(0.5f).samples).empty());
    Speech talk;
    REQUIRE(words_of(talk.silence(1.6f).say({kA, kI, kO, kE, kA, kU}, 3.0f).silence(0.5f).samples).empty());
    Speech after;  // and the next word counts again
    REQUIRE(words_of(after.silence(1.6f).say({kA, kI, kO}, 3.0f).silence(0.5f).say({kA, kI}).silence(0.4f).samples).size() == 1);
    REQUIRE(words_of(Speech{}.silence(4.0f).samples).empty());
}

TEST_CASE("A fan that starts becomes the room's noise", "[voice]") {
    Speech s;
    s.silence(1.6f);
    s.noise = 0.01f;
    s.silence(12.0f).say({kO, kA}, 0.4f, 0.6f).silence(0.5f);
    const auto words = words_of(s.samples);
    REQUIRE(words.size() == 1);
}

TEST_CASE("Words of very different lengths are not compared", "[voice]") {
    REQUIRE(std::isinf(voice_difference(word_of({kO, kA}, 0.2f), word_of({kO, kA}, 1.2f))));
    REQUIRE(std::isinf(voice_difference({}, word_of({kO, kA}))));
}
