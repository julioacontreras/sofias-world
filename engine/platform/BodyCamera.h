#pragma once

#include <cstdint>
#include <memory>

#include "platform/BodyPose.h"

namespace engine {

// The camera and the body-pose detector behind --body-control. macOS: AVFoundation and Vision
// (BodyCameraApple.mm); elsewhere start() reports Failed (BodyCameraNone.cpp).
//
// Everything slow (permission, opening the camera, detection) happens on its own queue, which drops
// images it has no time for; the main thread only copies the last pose. Images stay in memory until
// their pose is known and are never stored or sent anywhere.
class BodyCamera {
public:
    enum class Status : std::uint8_t { Starting, Denied, Failed, Running };
    struct Stats {
        std::uint64_t images = 0;     // detections done, with or without a person
        std::int64_t detect_ns = 0;   // their total time
    };

    BodyCamera();
    ~BodyCamera();  // stops the camera
    BodyCamera(const BodyCamera&) = delete;
    BodyCamera& operator=(const BodyCamera&) = delete;

    // Asks for permission if needed, then opens the default camera. Returns at once.
    void start();
    Status status() const;
    // Copies the pose found since the last call; false if there is none. captured_ns is on Clock::now_ns().
    bool take_pose(BodyPose& out);
    Stats stats() const;  // since start()

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace engine
