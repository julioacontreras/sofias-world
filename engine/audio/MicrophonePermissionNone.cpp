#include "audio/MicrophonePermission.h"

namespace engine {

void request_microphone(std::function<void(bool)> answer) { answer(true); }

}  // namespace engine
