#include "platform/GestureGamepad.h"

#include "platform/Input.h"

namespace engine {

void GestureGamepad::update(Input& input, const BodySignals* signals, bool real_gamepad) {
    if (real_gamepad) return forget();  // its own connection has reset the slot
    if (signals == nullptr) {
        if (connected_) input.handle(GamepadDisconnectedEvent{0});
        return forget();
    }
    if (!connected_) {
        input.handle(GamepadConnectedEvent{0});
        connected_ = true;
        sent_ = {};
    }
    const BodySignals& s = *signals;
    const auto button = [&](GamepadButton b, bool was, bool is) {
        if (was != is) input.handle(GamepadButtonEvent{0, b, is});
    };
    if (s.move != sent_.move) input.handle(GamepadAxisEvent{0, GamepadAxis::LeftX, static_cast<float>(s.move)});
    if (s.run != sent_.run) input.handle(GamepadAxisEvent{0, GamepadAxis::LeftTrigger, s.run ? 1.0f : 0.0f});
    button(GamepadButton::South, sent_.jump, s.jump);
    button(GamepadButton::West, sent_.use, s.use);
    button(GamepadButton::Start, sent_.again, s.again);
    sent_ = s;
}

}  // namespace engine
