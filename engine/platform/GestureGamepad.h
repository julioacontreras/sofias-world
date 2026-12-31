#pragma once

#include "platform/BodyGestures.h"

namespace engine {

class Input;

// Hands the player's gestures or words to the game as a gamepad in slot 0, so games need no code for them:
//   move = left stick X, run = left trigger, jump = south, use = west, again = start.
// A real gamepad in slot 0 has priority. Body control and voice control have one each; only one of
// them is on at a time, and the one that is off is updated first.
class GestureGamepad {
public:
    // Every frame. Null: the control is off and its gamepad goes away.
    void update(Input& input, const BodySignals* signals, bool real_gamepad);
    // Instead of update() while the camera or the microphone is not ready: what was sent stays.
    void wait(bool real_gamepad) {
        if (real_gamepad) forget();
    }

private:
    void forget() {
        connected_ = false;
        sent_ = {};
    }

    bool connected_ = false;
    BodySignals sent_;
};

}  // namespace engine
