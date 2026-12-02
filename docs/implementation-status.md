# PLAYLINK Receiver — Implementation Audit

## Product requirements
- Windows receiver for live SRT streams.
- FFmpeg decoding for H.264/H.265.
- NDI and Blackmagic DeckLink outputs selectable independently or simultaneously.
- FFmpeg runtime staged with the Windows installer.
- Device drivers are installed by the end user; no device drivers are bundled.
- End users should receive the approved server configuration without having to invent or manually enter private server credentials.

## Current code audit

### Ingest and decode
- The CMake Windows CI build includes native libsrt and FFmpeg. The SRT engine supports Caller and Listener, passphrase/key length, optional Stream ID, checked socket-option setup and a bounded 5-second Caller connect timeout.
- Caller mode sets the configured Stream ID before connecting. Listener mode reads the accepted caller's Stream ID and rejects a mismatch when an expected ID is configured. Stream IDs are limited to 512 bytes.
- Listener accept polling is non-blocking and remains active while waiting for a caller; cancellation is checked by the receiver worker.
- The MPEG-TS demuxer extracts H.264/H.265 packets, dimensions, frame rate, timestamps and codec initialization data. The pipeline feeds the packets to a persistent FFmpeg decoder and produces BGRA frames.
- These paths compile in CI. Real-world Caller/Listener interoperability, stream-ID policy, reconnect behavior and decoded-frame quality still require live-stream tests.
- Hardware decoding is not implemented; the decoder currently uses the FFmpeg software path.

### Windows application
- The Win32 GUI is connected to ReceiverWorker. Start/Stop run the receiver on a worker thread and status/frame callbacks are marshalled to the UI thread.
- The application displays a live BGRA preview when decoded frames arrive.
- The UI currently asks for SRT endpoint details. Approved server configuration delivery and secure persistence are not yet implemented; do not ship production server credentials embedded in the executable.
- The worker routes decoded frames to NDI when the NDI SDK is present and the NDI option is selected.
- NDI output uses the NDI video-send API, but CI does not currently compile the optional NDI SDK path. Runtime discovery and hardware/network validation remain outstanding.

### DeckLink and other outputs
- DeckLink COM discovery and device-name enumeration are implemented when built with the Blackmagic Desktop Video SDK. COM initialization is handled on the thread that owns the interfaces.
- An initial scheduled-video implementation now selects a display mode matching incoming dimensions and frame rate, creates BGRA frames, queues them with ScheduleVideoFrame, prerolls three frames and starts scheduled playback. A completion callback and shutdown cleanup are included.
- This implementation has only passed the SDK-disabled Windows CI build. The optional DeckLink SDK branch has not yet been compiled against an installed Blackmagic SDK, and no physical DeckLink hardware test has been performed. Pixel-format support, timing stability, callback/reference ownership and shutdown behavior remain acceptance tests.
- Do not treat SDI output as production-ready until the SDK-enabled build and physical hardware tests pass.
- GPU display output and audio output/synchronization are not implemented.

## Automated tests
- A transport-independent reconnect backoff helper and pure SRT configuration validation are covered by dedicated CTest executables.
- Reconnect tests verify exponential growth, the configured cap, minimum delay normalization, invalid attempt numbers and large attempt counts without requiring a live SRT endpoint.
- SRT configuration tests cover channel/host requirements, port bounds, latency and timeout constraints, Stream ID length, passphrase length and encryption key length before socket creation.
- The Windows CI workflow runs CTest after compiling the native application. Passing these unit tests does not replace Caller/Listener integration tests with real SRT peers.

## Build pipeline audit
- The Windows GitHub Actions workflow builds the GUI executable and a separate console diagnostics executable, runs diagnostics, stages FFmpeg/vcpkg runtime DLLs and licence notices, compiles the Inno Setup installer, and uploads a development artifact.
- Successful runs verified the Windows GUI executable, diagnostics executable and installer artifact. This is build evidence only; the installer has not yet been validated on a clean Windows installation.
- CI currently builds SRT and FFmpeg. It does not build the optional NDI or DeckLink SDK branches because those SDKs are not supplied to the runner.
- Visual C++ runtime dependencies, clean-machine installation, uninstall behavior and FFmpeg licence/package compliance still require release validation.

## Acceptance gates before production
1. Test SRT Caller and Listener against real senders, including encryption and Stream ID acceptance/rejection.
2. Test long-running live MPEG-TS reception, H.264/H.265 demux/decode, frame pacing and reconnect behavior.
3. Build and test NDI with the supported SDK/runtime; verify video output and receiver discovery on the target LAN.
4. Compile the scheduled DeckLink output path against the supported Blackmagic SDK; verify API/COM linkage, BGRA support, frame ownership, stable cadence and stop/restart behavior on physical devices.
5. Add audio ingest/output and synchronize it with video if required by the broadcast workflow.
6. Define how approved server settings are provisioned to end users, and implement secure storage for any secrets. Do not hardcode production credentials.
7. Test the installer on a clean supported Windows machine, including Visual C++ runtime prerequisites and FFmpeg shared-library dependencies.
8. Validate licensing notices and distribution conditions for FFmpeg, libsrt, NDI and the DeckLink SDK.
9. Run end-to-end acceptance tests with real SRT sources and the target NDI/DeckLink hardware.

## Current artifact classification
The current Windows artifact is a **development build**, not a production receiver. It has a working SRT/decode/preview path in code and a Windows installer generated by CI, but the installer has not been validated on a clean machine; NDI requires an SDK-enabled build; DeckLink scheduled SDI output is implemented in code but has not passed an SDK-enabled build or hardware test; audio output is not implemented. Do not use it for live broadcast until the relevant acceptance gates pass.
