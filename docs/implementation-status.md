# PLAYLINK Receiver — Implementation Audit

## Product requirements
- Windows receiver for live SRT streams.
- FFmpeg decoding for H.264/H.265.
- NDI and DeckLink outputs selectable independently or simultaneously.
- FFmpeg runtime installed with the application.
- Device drivers are installed by the end user; no device drivers are bundled.

## Current code audit
- CMake options for SRT, FFmpeg, NDI and DeckLink default to OFF.
- SRT ingest fails closed when native libsrt is unavailable. Listener accept polling is non-blocking; startup validates latency, receive timeout and encryption key length, and cleans up channel/socket state if socket creation fails. These paths compile, but real Caller/Listener interoperability and reconnect behavior still require live-stream tests.
- FrameDecoder owns a persistent FFmpeg decoder context, converts decoded frames to BGRA, and drains/queues all frames emitted by the codec. The SRT-to-MPEG-TS-to-decoder pipeline is now connected in the native code. The demuxer extracts H.264/H.265 packets, stream dimensions, frame rate, timestamp time base, and codec initialization data; the pipeline passes that metadata to the decoder. This path has compiled in CI but still needs live-stream interoperability and decoded-frame validation.
- Hardware decoding is not implemented yet; the decoder explicitly reports hardware acceleration as inactive.
- Unavailable output paths now fail closed instead of claiming successful sends. NDI has a real video-send call when the SDK is compiled; GPU display output and DeckLink frame scheduling are not complete yet.
- A first native Win32 GUI shell exists in src/app/WindowsMain.cpp. A separate ReceiverWorker now owns the SRT engine and decode pipeline on a dedicated worker thread and exposes status/frame callbacks; the GUI controls are not connected to it yet. Preview rendering and output routing are not wired. The separate src/main.cpp remains a console diagnostics harness and is used only by CI.
- The GUI is an initial shell only, not a usable receiver yet. Remaining work includes wiring Start/Stop to ReceiverWorker, marshaling callbacks safely to the UI thread, live preview rendering, configuration persistence, and real output selection and status.

## Build pipeline audit
- The Windows workflow builds the native GUI executable and a separate console diagnostics executable. The diagnostics target is run in CI; both executables are uploaded as a development artifact. This artifact is not yet a production receiver.
- vcpkg binary-package caching is verified: Windows workflow run 46755478351 restored the cache (78 MB; all 10 dependency packages restored) and configured/built the SRT + FFmpeg modules successfully.
- A successful compile is not acceptance evidence for live video. The acceptance gates below require real transport, demux, decode, output, and hardware tests.

## Acceptance gates before production
1. Native SRT build and real Caller/Listener connection tests, including listener state changing to connected only after a caller is accepted.
2. Connect SRT MPEG-TS packets to an FFmpeg libavformat demuxer, then feed elementary packets to the persistent decoder; validate BGRA frames with test streams.
3. Real NDI frame/audio transmission with SDK/runtime availability checks.
4. Real DeckLink mode selection, scheduled video frames and audio output.
5. UI settings persistence with encrypted secrets and no embedded credentials.
6. Installer packages FFmpeg runtime according to its licence and never packages device drivers.
7. Hardware validation on supported Windows systems.

## Current artifact classification
The current Windows GUI and diagnostics executables are **development builds only**. The GUI shell does not yet start live reception, decode preview frames, or route SDI/NDI output. Do not represent this artifact as a production receiver or use it for live broadcast.
