# engine/platform

The platform layer: the only code that includes SDL3. Nothing outside this folder sees an
SDL type.

- `Platform.h`: SDL session (init/shutdown), the event pump that turns OS events into
  engine events, gamepad slots, `sleep_precise`.
- `Window.h`: RAII window, high-DPI and (on macOS) Metal-capable; `native_handle()` gives
  graphics backends the OS window (NSWindow*, HWND, ...). `WindowDesc::hidden` creates it
  hidden and `show()` reveals it: the application shows the window only when the first scene
  can be drawn, because showing a window and the event pump after it cost 30-50 ms on macOS
  (Cocoa activation, measured in Phase 5), which used to land in frames 2-3.
- `Input.h`, `InputTypes.h`: polled keyboard, mouse and gamepad state with engine-level
  enums. Input contains no SDL code and is fed with the structs from `Events.h`, so tests
  can drive it with synthetic events.
- `BodyControl.h`: playing with the body in front of the camera. `BodyCamera.h` (macOS: AVFoundation
  and Vision, on its own queue) finds the player's joints, `BodyGestures.h` (portable, no clock) turns
  them into gestures, and `BodyControl` hands those to `Input` as gamepad 0; a real gamepad there has
  priority. The camera opens only with `--body-control` or when the game asks for it, never in
  automated runs, and its images are neither stored nor sent anywhere. The thresholds are in
  `BodyGestureConfig`. `BodyActions.h` compares poses, for players who record their own pose for an
  action. While it is on, the log shows every 5 s the images per second, the
  detection time and the delay from camera to game. macOS asks for the camera in the name of the app that starts the engine
  (the terminal, VS Code); the reason it shows for the engine itself is in `Info.plist`.
- `VoiceControl.h`: playing with the player's own words. `VoiceWords.h` (portable, no clock) cuts the sound of
  `audio/Microphone.h` into words, turns each into features (12 mel cepstral coefficients and the loudness
  every 10 ms) and compares them with the recordings by dynamic time warping; `VoiceControl` keeps her
  walking until another word. The thresholds are in `VoiceConfig`. The log shows each word, how near it was
  to its action and how long comparing took. The microphone opens like the camera: only when asked for, never in
  automated runs, and its sound is neither stored nor sent anywhere.
- `GestureGamepad.h`: how both controls play as gamepad 0. Only one of them is on at a time.
- `Events.h`: the engine events the platform publishes on `core/EventDispatcher.h`.
- `FileSystem.h`: path resolution and whole-file reads (blocking; not for the frame loop).
