#include "platform/VoiceControl.h"

#include <algorithm>
#include <span>

#include "audio/Microphone.h"
#include "core/Log.h"
#include "core/Time.h"

namespace engine {
namespace {

constexpr std::int64_t kJumpNs = 450'000'000;   // the button stays down: letting go cuts the jump short
constexpr std::int64_t kPulseNs = 100'000'000;  // "use" and "again"
constexpr std::int64_t kHeardNs = 900'000'000;  // how long heard() tells

constexpr std::array<const char*, kVoiceActionCount + 1> kNames{"walk left", "walk right", "run",   "stop",
                                                                "jump",      "use",        "again", "nothing"};

}  // namespace

VoiceControl::VoiceControl() = default;
VoiceControl::~VoiceControl() = default;

bool VoiceControl::start() {
    if (active_) return true;
    if (replaying()) {
        if (!load_mono_sound(desc_.replay_path, kVoiceRate, replay_)) {
            ENGINE_LOG_ERROR("Voice control: cannot read the sound {}", desc_.replay_path);
            return false;
        }
        ENGINE_LOG_INFO("Voice control: replaying {:.1f} s from {}", static_cast<double>(replay_.size()) / kVoiceRate,
                        desc_.replay_path);
    } else if (!desc_.microphone) {
        ENGINE_LOG_WARN("Voice control: automated runs never open the microphone (ENGINE_VOICE_REPLAY=file plays a sound)");
        return false;
    } else {
        microphone_ = std::make_unique<Microphone>();
        microphone_->start(kVoiceRate);
    }
    listener_ = VoiceListener{};
    replay_next_ = 0;
    replay_start_ns_ = -1;
    words_.clear();
    last_move_ = 1;
    release();
    active_ = true;
    return true;
}

void VoiceControl::stop() {
    if (!active_) return;
    active_ = false;
    microphone_.reset();
    words_.clear();
    release();
    ENGINE_LOG_INFO("Voice control: off");
}

void VoiceControl::release() {
    signals_ = {};
    heard_ = VoiceAction::Count;
}

VoiceState VoiceControl::state() const {
    if (microphone_ != nullptr) {
        switch (microphone_->status()) {
            case Microphone::Status::Starting: return VoiceState::Starting;
            case Microphone::Status::Denied: return VoiceState::Denied;
            case Microphone::Status::Failed: return VoiceState::Failed;
            case Microphone::Status::Running: break;
        }
    }
    return listener_.calibrating() ? VoiceState::Calibrating : VoiceState::Ready;
}

void VoiceControl::listen(std::int64_t now_ns) {
    samples_.clear();
    words_.clear();
    if (microphone_ != nullptr) {
        microphone_->read(samples_);
        listener_.feed(samples_, words_);
        return;
    }
    if (replay_start_ns_ < 0) replay_start_ns_ = now_ns;
    const auto until = static_cast<std::size_t>((now_ns - replay_start_ns_) / 1000 * kVoiceRate / 1'000'000);
    const std::size_t end = std::min(until, replay_.size());
    if (end <= replay_next_) return;
    listener_.feed(std::span(replay_).subspan(replay_next_, end - replay_next_), words_);
    replay_next_ = end;
}

void VoiceControl::act(VoiceAction action, std::int64_t now_ns) {
    switch (action) {
        case VoiceAction::WalkLeft:
        case VoiceAction::WalkRight:
            signals_.move = last_move_ = action == VoiceAction::WalkLeft ? -1 : 1;
            signals_.run = false;
            break;
        case VoiceAction::Run:
            signals_.move = last_move_;
            signals_.run = true;
            break;
        case VoiceAction::Stop:
            signals_.move = 0;
            signals_.run = false;
            break;
        case VoiceAction::Jump:
            signals_.jump = true;
            jump_ns_ = now_ns;
            break;
        case VoiceAction::Use:
            signals_.use = true;
            use_ns_ = now_ns;
            break;
        case VoiceAction::Again:
            signals_.again = true;
            again_ns_ = now_ns;
            break;
        case VoiceAction::Count: return;
    }
    heard_ = action;
    heard_ns_ = now_ns;
}

void VoiceControl::update(Input& input, std::int64_t now_ns, bool real_gamepad, bool focused) {
    if (!active_) {
        gamepad_.update(input, nullptr, real_gamepad);
        return;
    }
    if (state() < VoiceState::Calibrating) {
        words_.clear();
        gamepad_.wait(real_gamepad);
        return;
    }
    if (now_ns - jump_ns_ >= kJumpNs) signals_.jump = false;
    if (now_ns - use_ns_ >= kPulseNs) signals_.use = false;
    if (now_ns - again_ns_ >= kPulseNs) signals_.again = false;
    if (now_ns - heard_ns_ >= kHeardNs) heard_ = VoiceAction::Count;

    listen(now_ns);
    if (!focused) {
        words_.clear();
        release();
    }
    const bool any = std::any_of(actions_.begin(), actions_.end(), [](const auto& takes) { return !takes.empty(); });
    if (any) {
        for (const VoiceWord& word : words_) {
            const std::int64_t begin = Clock::now_ns();
            const VoiceMatch match = recognize_word(word, actions_);
            ENGINE_LOG_INFO("Voice control: {} (a word of {} ms, {:.2f} from {}; compared in {:.2f} ms)",
                            kNames[static_cast<std::size_t>(match.action)], word.frames.size() * 10, match.difference,
                            kNames[static_cast<std::size_t>(match.nearest)],
                            static_cast<double>(Clock::now_ns() - begin) * 1e-6);
            act(match.action, now_ns);
        }
    }
    gamepad_.update(input, &signals_, real_gamepad);
}

}  // namespace engine
