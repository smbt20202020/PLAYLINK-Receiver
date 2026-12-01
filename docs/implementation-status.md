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
- FrameDecoder currently copies a short section of packet bytes into a buffer and labels it a decoded frame. This is not video decoding.
- NDI and DeckLink fallback paths can report successful frame sends without sending frames to hardware/runtime.
- The current src/main.cpp is a console development harness. It contains hard-coded administrator and stream defaults; these must be removed before any distributable build.
- The previous GUI implementation exists in Git history, but depends on ImGui and FFmpeg integration that are not currently configured by the present CMake build.

## Acceptance gates before production
1. Native SRT build and real Caller/Listener connection tests.
2. Persistent FFmpeg decoder contexts and correctly converted BGRA frames.
3. Real NDI frame/audio transmission with SDK/runtime availability checks.
4. Real DeckLink mode selection, scheduled video frames and audio output.
5. UI settings persistence with encrypted secrets and no embedded credentials.
6. Installer packages FFmpeg runtime according to its licence and never packages device drivers.
7. Hardware validation on supported Windows systems.

## Current artifact classification
Any executable produced by the existing smoke-test workflow is a **development harness only**. It must not be represented as a production receiver or used for live broadcast.
