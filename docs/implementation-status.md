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
- FrameDecoder owns a persistent FFmpeg decoder context, converts decoded frames to BGRA, and now drains/queues all frames emitted by the codec rather than silently dropping additional frames from a packet. Its input is still compressed elementary H.264/H.265 packets; the SRT MPEG-TS demuxing stage is not connected, so a normal SRT MPEG-TS stream cannot yet be passed directly into this decoder.
- Hardware decoding is not implemented yet; the decoder explicitly reports hardware acceleration as inactive.
- Unavailable output paths now fail closed instead of claiming successful sends. NDI has a real video-send call when the SDK is compiled; GPU display output and DeckLink frame scheduling are not complete yet.
- The current src/main.cpp is a console diagnostics harness only. It does not start live ingest, decode, or output. Embedded administrator and stream secrets were removed from this entry point.
- No complete Windows GUI source files are present in the current tree or in the recent GUI-related commits inspected. An older CMake revision referenced Dear ImGui, but the repository tree at that revision did not contain the ImGui sources or a window implementation. Therefore, the GUI must be implemented; it cannot honestly be described as restored.

## Build pipeline audit
- The Windows workflow currently builds a console diagnostics harness and uploads that executable; the artifact is not a GUI receiver.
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
Any executable produced by the existing smoke-test workflow is a **development harness only**. Run 46755478351 built and uploaded the harness successfully, but it only reports compiled module availability; it does not receive or output live video. It must not be represented as a production receiver or used for live broadcast.
