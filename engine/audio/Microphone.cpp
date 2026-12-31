#include "audio/Microphone.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>

#include <miniaudio.h>

#include "audio/MicrophonePermission.h"
#include "core/Log.h"

namespace engine {

struct Microphone::Impl {
    std::atomic<Status> status{Status::Starting};
    std::mutex mutex;  // guards opening and closing, never the callback
    bool closed = false;
    std::thread opener;
    ma_pcm_rb ring{};
    ma_device device{};
    bool ring_ready = false, device_ready = false;

    static void on_samples(ma_device* device, void*, const void* input, ma_uint32 frames) {
        auto& self = *static_cast<Impl*>(device->pUserData);
        const auto* from = static_cast<const float*>(input);
        while (frames > 0 && from != nullptr) {
            ma_uint32 n = frames;
            void* to = nullptr;
            // Full (the game is stopped in a debugger): the rest is dropped.
            if (ma_pcm_rb_acquire_write(&self.ring, &n, &to) != MA_SUCCESS || n == 0) return;
            std::memcpy(to, from, n * sizeof(float));
            ma_pcm_rb_commit_write(&self.ring, n);
            from += n;
            frames -= n;
        }
    }

    void fail(const char* what) {
        ENGINE_LOG_WARN("Voice control: {}; use the keyboard or a gamepad", what);
        status = Status::Failed;
    }

    // On the opener thread: starting an input device takes a while (Bluetooth: seconds).
    void open(std::uint32_t rate) {
        const std::lock_guard lock(mutex);
        if (closed) return;
        if (ma_pcm_rb_init(ma_format_f32, 1, rate, nullptr, nullptr, &ring) != MA_SUCCESS) return fail("out of memory");
        ring_ready = true;
        ma_device_config config = ma_device_config_init(ma_device_type_capture);
        config.capture.format = ma_format_f32;
        config.capture.channels = 1;
        config.sampleRate = rate;
        config.periodSizeInMilliseconds = 10;
        config.dataCallback = &on_samples;
        config.pUserData = this;
        if (ma_device_init(nullptr, &config, &device) != MA_SUCCESS) return fail("no microphone can be opened");
        device_ready = true;
        if (ma_device_start(&device) != MA_SUCCESS) return fail("the microphone did not start");
        ENGINE_LOG_INFO("Voice control: microphone on ({})", device.capture.name);
        status = Status::Running;
    }

    void close() {
        {
            const std::lock_guard lock(mutex);
            closed = true;
        }
        if (opener.joinable()) opener.join();
        if (device_ready) ma_device_uninit(&device);
        if (ring_ready) ma_pcm_rb_uninit(&ring);
        device_ready = ring_ready = false;
    }
};

Microphone::Microphone() : impl_(std::make_shared<Impl>()) {}

Microphone::~Microphone() { impl_->close(); }

void Microphone::start(std::uint32_t sample_rate) {
    request_microphone([weak = std::weak_ptr<Impl>(impl_), sample_rate](bool granted) {
        const std::shared_ptr<Impl> self = weak.lock();
        if (self == nullptr) return;
        if (!granted) {
            ENGINE_LOG_WARN("Voice control: no permission to use the microphone. Allow it in System Settings > Privacy & "
                            "Security > Microphone for the app that starts the engine (the terminal or the editor)");
            self->status = Status::Denied;
            return;
        }
        const std::lock_guard lock(self->mutex);
        // close() joins the thread, so it may use the Impl without owning it.
        if (!self->closed) self->opener = std::thread([impl = self.get(), sample_rate] { impl->open(sample_rate); });
    });
}

Microphone::Status Microphone::status() const { return impl_->status; }

void Microphone::read(std::vector<float>& out) {
    if (status() != Status::Running) return;
    for (;;) {
        ma_uint32 n = ma_pcm_rb_available_read(&impl_->ring);
        void* from = nullptr;
        if (n == 0 || ma_pcm_rb_acquire_read(&impl_->ring, &n, &from) != MA_SUCCESS || n == 0) return;
        const auto* samples = static_cast<const float*>(from);
        out.insert(out.end(), samples, samples + n);
        ma_pcm_rb_commit_read(&impl_->ring, n);
    }
}

bool load_mono_sound(const std::string& path, std::uint32_t sample_rate, std::vector<float>& out) {
    ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 1, sample_rate);
    ma_uint64 frames = 0;
    void* data = nullptr;
    if (ma_decode_file(path.c_str(), &config, &frames, &data) != MA_SUCCESS) return false;
    const auto* samples = static_cast<const float*>(data);
    out.assign(samples, samples + frames);
    ma_free(data, nullptr);
    return !out.empty();
}

}  // namespace engine
