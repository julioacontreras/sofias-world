#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace engine {

// The default microphone as mono samples, for voice control (platform/VoiceControl.h).
//
// Permission is asked for without blocking (MicrophonePermission.h) and the device opens on its own
// thread; its callback only copies samples into a ring buffer, which the main thread empties. The
// sound stays in memory until it is read and is never stored or sent anywhere.
class Microphone {
public:
    enum class Status : std::uint8_t { Starting, Denied, Failed, Running };

    Microphone();
    ~Microphone();  // closes the device
    Microphone(const Microphone&) = delete;
    Microphone& operator=(const Microphone&) = delete;

    // Asks for permission if needed, then opens the device. Returns at once.
    void start(std::uint32_t sample_rate);
    Status status() const;
    // Appends the samples that came since the last call.
    void read(std::vector<float>& out);

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;  // shared with the permission's answer, which may come late
};

// Reads a whole sound file (WAV, FLAC, MP3) as mono samples. False if it cannot be read.
bool load_mono_sound(const std::string& path, std::uint32_t sample_rate, std::vector<float>& out);

}  // namespace engine
