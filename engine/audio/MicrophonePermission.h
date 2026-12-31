#pragma once

#include <functional>

namespace engine {

// Asks the system whether the microphone may be used and calls `answer` once, maybe on another thread
// and maybe much later (the player reads a dialog). macOS: MicrophonePermissionApple.mm. Elsewhere there
// is nothing to ask and the answer is yes at once.
void request_microphone(std::function<void(bool granted)> answer);

}  // namespace engine
