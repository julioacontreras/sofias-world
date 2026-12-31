#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "platform/BodyGestures.h"
#include "platform/GestureGamepad.h"
#include "platform/VoiceWords.h"

namespace engine {

class Input;
class Microphone;

enum class VoiceState : std::uint8_t {
    Starting,     // the microphone is starting or waits for permission
    Denied,       // no permission to use the microphone
    Failed,       // no microphone
    Calibrating,  // measures the noise of the room: the player should be silent
    Ready,
};

// Playing with the voice, turned on by the game (Lua input.set_voice_control) or from the start with
// --voice-control. The player has recorded a word of their own for each action (VoiceWords.h); it
// reaches the game as a gamepad in slot 0 (GestureGamepad.h). Walking goes on until another word:
//   walk_left, walk_right   walk that way (no longer running)
//   run                     run the way she walks, or walked last
//   stop                    stand still
//   jump, use, again        press their button; walking goes on
//
// Development: ENGINE_VOICE_REPLAY=file plays a sound file instead of the microphone, in game time, also
// headless. The microphone's sound is never written.
class VoiceControl {
public:
    struct Desc {
        bool microphone = true;   // false: only a replay (automated runs never open the microphone)
        std::string replay_path;  // not empty: replaces the microphone
    };

    VoiceControl();
    ~VoiceControl();

    void configure(const Desc& desc) { desc_ = desc; }
    // Turns it on; the microphone opens in the background (state() tells). False (logged) if there is
    // nothing to listen to. Nothing happens if it is on already.
    bool start();
    // Turns it off and closes the microphone; the gamepad goes away in the next update().
    void stop();
    bool active() const { return active_; }

    // The player's words; they stay when it is turned off and on.
    void set_actions(VoiceActions actions) { actions_ = std::move(actions); }
    // Stops walking and lets go of every button, as when a scene starts.
    void release();

    // Every frame, after the OS events. `now_ns` is Clock::now_ns(), or the game time with a replay.
    // Without focus nothing is heard and everything is released.
    void update(Input& input, std::int64_t now_ns, bool real_gamepad, bool focused);

    bool replaying() const { return !desc_.replay_path.empty(); }
    VoiceState state() const;
    const BodySignals& signals() const { return signals_; }
    float level() const { return listener_.level(); }
    bool speaking() const { return listener_.speaking(); }
    // The word that ended in this frame, understood or not; null if none did.
    const VoiceWord* word() const { return words_.empty() ? nullptr : &words_.back(); }
    // The last word understood, for a moment after it; Count = none.
    VoiceAction heard() const { return heard_; }

private:
    void listen(std::int64_t now_ns);
    void act(VoiceAction action, std::int64_t now_ns);

    Desc desc_;
    bool active_ = false;
    std::unique_ptr<Microphone> microphone_;  // null while off or replaying
    std::vector<float> replay_;
    std::size_t replay_next_ = 0;
    std::int64_t replay_start_ns_ = -1;
    VoiceListener listener_;
    std::vector<float> samples_;
    std::vector<VoiceWord> words_;
    VoiceActions actions_{};
    BodySignals signals_;
    int last_move_ = 1;
    VoiceAction heard_ = VoiceAction::Count;
    std::int64_t heard_ns_ = 0;
    std::int64_t jump_ns_ = 0, use_ns_ = 0, again_ns_ = 0;
    GestureGamepad gamepad_;
};

}  // namespace engine
