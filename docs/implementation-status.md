# PLAYLINK Receiver — Implementation Audit

## Product requirements
- Windows receiver for live SRT streams.
- FFmpeg decoding for H.264/H.265.
- NDI and DeckLink outputs selectable independently or simultaneously.
- FFmpeg runtime installed with the application.
- Device drivers are installed by the end user; no device drivers are bundled.

## Current code audit
- CMake options for SRT, FFmpeg, NDI and DeckLink default to OFF.
- SRT ingest reports a successful/connected state in fallback mode even when native libsrt is not compiled. This must be changed before the UI can rely on connection status.
- FrameDecoder now owns a persistent FFmpeg decoder context and converts decoded frames to BGRA when FFmpeg is enabled. It currently accepts elementary H.264/H.265 packets; the SRT MPEG-TS demuxing stage is not yet connected, so a normal SRT MPEG-TS stream cannot yet be passed directly into this decoder.
- Hardware decoding is not implemented yet; the decoder explicitly reports hardware acceleration as inactive.
- Unavailable output paths now fail closed instead of claiming successful sends. NDI has a real video-send call when the SDK is compiled; GPU display output and DeckLink frame scheduling are not complete yet.
- The current src/main.cpp is a console diagnostics harness only. It does not start live ingest, decode, or output. Embedded administrator and stream secrets were removed from this entry point.
- No complete Windows GUI source files are present in the current tree or in the recent GUI-related commits inspected. An older CMake revision referenced Dear ImGui, but the repository tree at that revision did not contain the ImGui sources or a window implementation. Therefore, the GUI must be implemented; it cannot honestly be described as restored.

## Build pipeline audit
- The Windows workflow currently builds a console diagnostics harness and uploads that executable; the artifact is not a GUI receiver.
- vcpkg binary-package caching has been added to the development workflow. Its effectiveness must be confirmed from a later run showing cache hits; the first run after this change may still build dependencies.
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
Any executable produced by the existing smoke-test workflow is a **development harness only**. It must not be represented as a production receiver or used for live broadcast.
