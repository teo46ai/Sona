# Voice and screen sharing

## Voice

- Opus at 48 kHz, RNNoise noise suppression, echo cancellation, optional keyboard click suppression.
- Input modes: voice activity, push-to-talk (global key on Windows) and continuous.
- Per-user volume; mute and deafen; microphone test with level meter.

## Screen sharing

- Share a screen or a single window, optionally with system audio (Sona's own audio is excluded).
- H.264. On Windows the encoder is chosen in this order: NVENC, AMF, Quick Sync, Media Foundation,
  x264. Achievable resolution and frame rate depend on hardware and network.
- Quality adapts to the viewers' packet loss.
- On Windows a red frame fades around the shared screen or window when a stream starts. For screen
  sharing, Sona asks Windows to exclude the frame from capture and shows it only if Windows accepts
  the request. That the frame is absent from the video viewers receive has **not** been verified on
  a real screen; see [the manual check](#checking-the-share-frame). Linux shows no frame.
- Viewers can use a grid or focus layout, full screen and per-stream volume.

Voice and screen data pass through the server, so the server needs enough upload bandwidth for every
viewer of every stream.

## Checking the share frame

This needs two computers, or a friend who watches your stream.

1. Start sharing a whole screen. A red frame appears around it and fades out after about 3 seconds.
2. The viewer watches from the first moment (or records their window) and looks for red edges.
3. Clicks near the screen edge during the frame must reach the window below.
4. Repeat on a second monitor, and on a monitor with a different scaling percentage, if you have one.
5. Share a single window: note whether the frame is drawn around the correct window.

If the viewer sees the red frame, report it with the Windows version and the monitor layout.
