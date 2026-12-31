// Without asking, macOS gives silence instead of an error when the microphone is not allowed.

#import <AVFoundation/AVFoundation.h>

#include "audio/MicrophonePermission.h"

namespace engine {

void request_microphone(std::function<void(bool)> answer) {
    const AVAuthorizationStatus status = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
    if (status != AVAuthorizationStatusNotDetermined) {
        answer(status == AVAuthorizationStatusAuthorized);
        return;
    }
    [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio
                             completionHandler:^(BOOL granted) {
                               answer(granted == YES);
                             }];
}

}  // namespace engine
