// Platforms without a body-pose detector: --body-control says so and the game goes on without it.
#include "core/Log.h"
#include "platform/BodyCamera.h"

namespace engine {

struct BodyCamera::Impl {};

BodyCamera::BodyCamera() = default;
BodyCamera::~BodyCamera() = default;
void BodyCamera::start() { ENGINE_LOG_WARN("Body control: only available on macOS; use the keyboard or a gamepad"); }
BodyCamera::Status BodyCamera::status() const { return Status::Failed; }
bool BodyCamera::take_pose(BodyPose&) { return false; }
BodyCamera::Stats BodyCamera::stats() const { return {}; }

}  // namespace engine
