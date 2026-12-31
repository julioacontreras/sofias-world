#include "platform/BodyControl.h"

#include <algorithm>
#include <format>
#include <sstream>

#include "core/Log.h"

namespace engine {
namespace {

constexpr std::int64_t kReportEveryNs = 5'000'000'000;
constexpr std::int64_t kForgetPoseNs = 500'000'000;  // pose() is not shown after this long

double ms(std::int64_t ns) { return static_cast<double>(ns) * 1e-6; }

}  // namespace

bool load_body_recording(const std::string& path, std::vector<BodyPose>& out) {
    std::ifstream file(path);
    if (!file) return false;
    out.clear();
    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || line.front() == '#') continue;
        std::istringstream in(line);
        BodyPose pose;
        double t = 0.0;
        in >> t >> pose.aspect;
        for (BodyPoint& p : pose.joints) in >> p.x >> p.y >> p.confidence;
        if (!in) return false;
        pose.captured_ns = static_cast<std::int64_t>(t * 1e9);
        if (!out.empty() && pose.captured_ns < out.back().captured_ns) return false;
        out.push_back(pose);
    }
    return !out.empty();
}

std::string body_recording_line(const BodyPose& pose, std::int64_t start_ns) {
    std::string line = std::format("{:.4f} {:.4f}", static_cast<double>(pose.captured_ns - start_ns) * 1e-9, pose.aspect);
    for (const BodyPoint& p : pose.joints) line += std::format(" {:.4f} {:.4f} {:.2f}", p.x, p.y, p.confidence);
    return line;
}

bool BodyControl::start() {
    if (active_) return true;
    if (replaying()) {
        if (!load_body_recording(desc_.replay_path, replay_)) {
            ENGINE_LOG_ERROR("Body control: cannot read the recording {}", desc_.replay_path);
            return false;
        }
        ENGINE_LOG_INFO("Body control: replaying {} poses from {}", replay_.size(), desc_.replay_path);
    } else if (!desc_.camera) {
        ENGINE_LOG_WARN("Body control: automated runs never open the camera (ENGINE_BODY_REPLAY=file plays a recording)");
        return false;
    } else {
        if (!desc_.record_path.empty()) {
            record_.open(desc_.record_path);
            if (record_) record_ << "# engine body poses: seconds aspect, then x y confidence of every joint\n";
            else ENGINE_LOG_WARN("Body control: cannot write {}", desc_.record_path);
        }
        camera_ = std::make_unique<BodyCamera>();
        camera_->start();
    }
    gestures_ = BodyGestures{};
    gestures_.set_actions(actions_);
    has_pose_ = false;
    replay_next_ = 0;
    start_ns_ = -1;
    report_ns_ = 0;
    reported_ = {};
    active_ = true;
    return true;
}

void BodyControl::stop() {
    if (!active_) return;
    active_ = false;
    camera_.reset();
    if (record_.is_open()) record_.close();
    has_pose_ = false;
    ENGINE_LOG_INFO("Body control: off");
}

BodyState BodyControl::state() const {
    if (camera_ != nullptr) {
        switch (camera_->status()) {
            case BodyCamera::Status::Starting: return BodyState::Starting;
            case BodyCamera::Status::Denied: return BodyState::Denied;
            case BodyCamera::Status::Failed: return BodyState::Failed;
            case BodyCamera::Status::Running: break;
        }
    }
    return gestures_.state();
}

bool BodyControl::next_pose(std::int64_t now_ns) {
    if (camera_ != nullptr) return camera_->take_pose(pose_);
    bool found = false;
    if (start_ns_ < 0) start_ns_ = now_ns;
    while (replay_next_ < replay_.size() && replay_[replay_next_].captured_ns <= now_ns - start_ns_) {
        pose_ = replay_[replay_next_++];
        pose_.captured_ns += start_ns_;
        found = true;
    }
    return found;
}

void BodyControl::update(Input& input, std::int64_t now_ns, bool real_gamepad, bool focused) {
    if (!active_) {
        gamepad_.update(input, nullptr, real_gamepad);
        return;
    }
    const bool fresh = next_pose(now_ns);
    if (fresh) {
        if (record_.is_open()) {
            if (start_ns_ < 0) start_ns_ = pose_.captured_ns;
            record_ << body_recording_line(pose_, start_ns_) << '\n';
        }
        const std::int64_t delay = now_ns - pose_.captured_ns;
        delay_sum_ns_ += delay;
        delay_max_ns_ = std::max(delay_max_ns_, delay);
        ++delays_;
    }
    has_pose_ = fresh || (has_pose_ && now_ns - pose_.captured_ns < kForgetPoseNs);
    gestures_.update(fresh ? &pose_ : nullptr, now_ns);
    if (camera_ != nullptr) report(now_ns);

    if (state() < BodyState::Searching) {
        gamepad_.wait(real_gamepad);
        return;
    }
    const BodySignals signals = focused ? gestures_.signals() : BodySignals{};
    gamepad_.update(input, &signals, real_gamepad);
}

void BodyControl::report(std::int64_t now_ns) {
    if (report_ns_ == 0) report_ns_ = now_ns;
    if (now_ns - report_ns_ < kReportEveryNs) return;
    const BodyCamera::Stats stats = camera_->stats();
    const std::uint64_t images = stats.images - reported_.images;
    if (images > 0) {
        ENGINE_LOG_INFO("Body control: {:.1f} images/s, detection {:.1f} ms, camera to game avg {:.0f} ms, worst {:.0f} ms "
                        "({} poses)",
                        static_cast<double>(images) * 1e9 / static_cast<double>(now_ns - report_ns_),
                        ms(stats.detect_ns - reported_.detect_ns) / static_cast<double>(images),
                        delays_ > 0 ? ms(delay_sum_ns_) / delays_ : 0.0, ms(delay_max_ns_), delays_);
    }
    reported_ = stats;
    report_ns_ = now_ns;
    delay_sum_ns_ = delay_max_ns_ = 0;
    delays_ = 0;
}

}  // namespace engine
