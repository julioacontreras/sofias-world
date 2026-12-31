// The camera (AVFoundation) and the body-pose detector (Vision) of --body-control on macOS.

#import <AVFoundation/AVFoundation.h>
#import <Vision/Vision.h>

#include <atomic>
#include <mutex>
#include <vector>

#include "core/Log.h"
#include "core/Time.h"
#include "platform/BodyCamera.h"
#include "platform/BodyGestures.h"

namespace engine {
namespace {

// Shared by the main thread, the camera queue and the permission dialog's answer, which may come
// after the BodyCamera is gone.
struct Shared {
    std::atomic<BodyCamera::Status> status{BodyCamera::Status::Starting};
    std::atomic<bool> stopped{false};
    std::mutex mutex;  // guards what follows; held only to copy
    BodyPose pose;
    bool fresh = false;
    BodyCamera::Stats stats;
};

}  // namespace
}  // namespace engine

// Receives the images on the camera queue and turns each into a pose.
@interface EngineBodyDetector : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate>
- (instancetype)initWithShared:(std::shared_ptr<engine::Shared>)shared;
@end

@implementation EngineBodyDetector {
    std::shared_ptr<engine::Shared> _shared;
    VNDetectHumanBodyPoseRequest* _request;
    NSArray<VNHumanBodyPoseObservationJointName>* _names;  // in the order of BodyJoint
    std::vector<engine::BodyPose> _people;
    engine::BodyPose _followed;
    BOOL _following;
    BOOL _failed;
}

- (instancetype)initWithShared:(std::shared_ptr<engine::Shared>)shared {
    if ((self = [super init])) {
        _shared = std::move(shared);
        _request = [[VNDetectHumanBodyPoseRequest alloc] init];
        _names = @[
            VNHumanBodyPoseObservationJointNameNose, VNHumanBodyPoseObservationJointNameNeck,
            VNHumanBodyPoseObservationJointNameLeftShoulder, VNHumanBodyPoseObservationJointNameRightShoulder,
            VNHumanBodyPoseObservationJointNameLeftElbow, VNHumanBodyPoseObservationJointNameRightElbow,
            VNHumanBodyPoseObservationJointNameLeftWrist, VNHumanBodyPoseObservationJointNameRightWrist,
            VNHumanBodyPoseObservationJointNameLeftHip, VNHumanBodyPoseObservationJointNameRightHip,
            VNHumanBodyPoseObservationJointNameLeftKnee, VNHumanBodyPoseObservationJointNameRightKnee,
            VNHumanBodyPoseObservationJointNameLeftAnkle, VNHumanBodyPoseObservationJointNameRightAnkle
        ];
    }
    return self;
}

- (void)captureOutput:(AVCaptureOutput*)output
    didOutputSampleBuffer:(CMSampleBufferRef)sample
           fromConnection:(AVCaptureConnection*)connection {
    (void)output;
    (void)connection;
    if (_shared->stopped) return;
    @autoreleasepool {
        CVPixelBufferRef image = CMSampleBufferGetImageBuffer(sample);
        if (image == nullptr) return;
        // The image's age, on the camera's clock, puts its time on the engine's.
        const CMTime age = CMTimeSubtract(CMClockGetTime(CMClockGetHostTimeClock()),
                                          CMSampleBufferGetPresentationTimeStamp(sample));
        const std::int64_t begin = engine::Clock::now_ns();
        const double age_s = CMTIME_IS_NUMERIC(age) ? CMTimeGetSeconds(age) : 0.0;
        const std::int64_t captured =
            begin - (age_s > 0.0 && age_s < 1.0 ? static_cast<std::int64_t>(age_s * 1e9) : 0);
        const float aspect = static_cast<float>(CVPixelBufferGetWidth(image)) /
                             static_cast<float>(CVPixelBufferGetHeight(image));

        VNImageRequestHandler* handler = [[VNImageRequestHandler alloc] initWithCVPixelBuffer:image options:@{}];
        NSError* error = nil;
        if (![handler performRequests:@[ _request ] error:&error]) {
            if (!_failed) ENGINE_LOG_WARN("Body control: detection failed: {}", [[error localizedDescription] UTF8String]);
            _failed = YES;
            return;
        }
        _people.clear();
        for (VNHumanBodyPoseObservation* person in _request.results) {
            engine::BodyPose pose;
            pose.aspect = aspect;
            pose.captured_ns = captured;
            for (std::size_t i = 0; i < engine::kBodyJointCount; ++i) {
                VNRecognizedPoint* p = [person recognizedPointForJointName:_names[i] error:nil];
                if (p == nil) continue;
                // Vision: [0, 1] on both axes from the lower left corner.
                pose.joints[i] = {static_cast<float>(p.location.x) * aspect, 1.0f - static_cast<float>(p.location.y),
                                  p.confidence};
            }
            _people.push_back(pose);
        }
        if (_following && captured - _followed.captured_ns > 1'000'000'000) _following = NO;
        const std::size_t who = engine::select_body(_people, _following ? &_followed : nullptr);
        const bool found = who < _people.size();
        if (found) {
            _followed = _people[who];
            _following = YES;
        }
        const std::int64_t took = engine::Clock::now_ns() - begin;
        const std::lock_guard lock(_shared->mutex);
        ++_shared->stats.images;
        _shared->stats.detect_ns += took;
        if (found) {
            _shared->pose = _followed;
            _shared->fresh = true;
        }
    }
}
@end

namespace engine {

struct BodyCamera::Impl {
    std::shared_ptr<Shared> shared = std::make_shared<Shared>();
    dispatch_queue_t queue = dispatch_queue_create("engine.body_camera", DISPATCH_QUEUE_SERIAL);
    AVCaptureSession* session = [[AVCaptureSession alloc] init];
    EngineBodyDetector* detector = [[EngineBodyDetector alloc] initWithShared:shared];
};

namespace {

void fail(Shared& shared, const char* what) {
    ENGINE_LOG_WARN("Body control: {}; use the keyboard or a gamepad", what);
    shared.status = BodyCamera::Status::Failed;
}

// On the camera queue.
void open_camera(Shared& shared, AVCaptureSession* session, EngineBodyDetector* detector, dispatch_queue_t queue) {
    if (shared.stopped) return;
    // Center Stage crops and pans to follow the player, which would hide exactly the motion we read.
    if (@available(macOS 12.3, *)) {
        AVCaptureDevice.centerStageControlMode = AVCaptureCenterStageControlModeApp;
        AVCaptureDevice.centerStageEnabled = NO;
    }
    AVCaptureDevice* device = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
    if (device == nil) return fail(shared, "no camera found");
    NSError* error = nil;
    AVCaptureDeviceInput* input = [AVCaptureDeviceInput deviceInputWithDevice:device error:&error];
    if (input == nil) return fail(shared, "the camera cannot be opened");

    AVCaptureVideoDataOutput* output = [[AVCaptureVideoDataOutput alloc] init];
    output.alwaysDiscardsLateVideoFrames = YES;
    [output setSampleBufferDelegate:detector queue:queue];

    [session beginConfiguration];
    if ([session canSetSessionPreset:AVCaptureSessionPreset640x480]) session.sessionPreset = AVCaptureSessionPreset640x480;
    const bool ok = [session canAddInput:input] && [session canAddOutput:output];
    if (ok) {
        [session addInput:input];
        [session addOutput:output];
    }
    [session commitConfiguration];
    if (!ok) return fail(shared, "the camera cannot be used");
    [session startRunning];
    if (!session.running) return fail(shared, "the camera did not start");
    ENGINE_LOG_INFO("Body control: camera on ({})", [device.localizedName UTF8String]);
    shared.status = BodyCamera::Status::Running;
}

}  // namespace

BodyCamera::BodyCamera() : impl_(std::make_unique<Impl>()) {}

BodyCamera::~BodyCamera() {
    impl_->shared->stopped = true;
    AVCaptureSession* session = impl_->session;
    dispatch_sync(impl_->queue, ^{
      if (session.running) [session stopRunning];
    });
}

void BodyCamera::start() {
    std::shared_ptr<Shared> shared = impl_->shared;
    AVCaptureSession* session = impl_->session;
    EngineBodyDetector* detector = impl_->detector;
    dispatch_queue_t queue = impl_->queue;
    void (^answer)(BOOL) = ^(BOOL granted) {
      if (!granted) {
          ENGINE_LOG_WARN("Body control: no permission to use the camera. Allow it in System Settings > Privacy & "
                          "Security > Camera for the app that starts the engine (the terminal or the editor)");
          shared->status = Status::Denied;
          return;
      }
      dispatch_async(queue, ^{
        open_camera(*shared, session, detector, queue);
      });
    };
    switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo]) {
        case AVAuthorizationStatusAuthorized: answer(YES); break;
        case AVAuthorizationStatusNotDetermined:
            [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo completionHandler:answer];
            break;
        default: answer(NO); break;
    }
}

BodyCamera::Status BodyCamera::status() const { return impl_->shared->status; }

bool BodyCamera::take_pose(BodyPose& out) {
    const std::lock_guard lock(impl_->shared->mutex);
    if (!impl_->shared->fresh) return false;
    out = impl_->shared->pose;
    impl_->shared->fresh = false;
    return true;
}

BodyCamera::Stats BodyCamera::stats() const {
    const std::lock_guard lock(impl_->shared->mutex);
    return impl_->shared->stats;
}

}  // namespace engine
