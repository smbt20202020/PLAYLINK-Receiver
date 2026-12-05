#include "app/ReceiverWorker.hpp"

#include "core/AccessControl.hpp"
#include "core/ChannelManager.hpp"
#include "core/ChannelProfile.hpp"
#include "ingest/SrtIngestEngine.hpp"
#include "pipeline/VideoIngestPipeline.hpp"
#include "output/OutputDevices.hpp"
#include "output/WasapiAudioOutput.hpp"
#include "decode/AudioPlaybackQueue.hpp"
#include "decode/MediaPresentationScheduler.hpp"
#include "decode/MediaStartupPolicy.hpp"
#include "decode/PresentationWait.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <random>
#include <limits>
#include <deque>
#include <variant>
#include <string>
#include <thread>
#include <utility>

namespace playlink::app {
namespace {

std::string CreateEphemeralAdminToken() {
    // This token only authorizes the in-memory channel bootstrap. Generate a
    // fresh, unpredictable value for each worker instead of embedding a
    // reusable administrator secret in the executable.
    std::random_device random;
    static constexpr char hex[] = "0123456789abcdef";
    std::string token;
    token.reserve(64);
    for (int i = 0; i < 32; ++i) {
        const unsigned int value = random() & 0xffU;
        token.push_back(hex[(value >> 4U) & 0x0fU]);
        token.push_back(hex[value & 0x0fU]);
    }
    return token;
}

} // namespace

ReceiverWorker::~ReceiverWorker() {
    Stop();
}

bool ReceiverWorker::Start(ingest::SrtIngestConfig config,
                           ReceiverOutputConfig outputConfig,
                           StatusCallback statusCallback,
                           FrameCallback frameCallback,
                           std::string& outError) {
    outError.clear();
    if (running_.load() || thread_.joinable()) {
        outError = "Receiver worker is already running; stop it before starting again.";
        return false;
    }
    if (config.channelId.empty()) {
        outError = "A channel ID is required.";
        return false;
    }

    statusCallback_ = std::move(statusCallback);
    frameCallback_ = std::move(frameCallback);
    stopRequested_.store(false);
    running_.store(true);
    try {
        thread_ = std::thread(&ReceiverWorker::Run, this, std::move(config), std::move(outputConfig));
    } catch (...) {
        running_.store(false);
        statusCallback_ = {};
        frameCallback_ = {};
        outError = "Could not create the receiver worker thread.";
        return false;
    }
    return true;
}

void ReceiverWorker::Stop() {
    stopRequested_.store(true);
    if (thread_.joinable()) {
        thread_.join();
    }
    running_.store(false);
    statusCallback_ = {};
    frameCallback_ = {};
}

void ReceiverWorker::Run(ingest::SrtIngestConfig config, ReceiverOutputConfig outputConfig) {
    const auto report = [this](const std::string& message) noexcept {
        try {
            if (statusCallback_) statusCallback_(message);
        } catch (...) {
            // A UI/status callback must never terminate the receiver thread.
        }
    };
    // Mark the worker as stopped on every exit without publishing a
    // generic status message. A completion message here would overwrite the
    // useful SRT/pipeline error already sent through the status callback.
    struct CompletionNotifier {
        std::atomic<bool>& running;
        ~CompletionNotifier() noexcept {
            running.store(false);
        }
    } completion{running_};

    try {
        // ChannelManager requires an administrator session to register a
        // channel. This short-lived in-memory bootstrap is never persisted.
        const std::string bootstrapToken = CreateEphemeralAdminToken();
        core::AccessControl access(bootstrapToken);
        if (!access.UnlockAdmin(bootstrapToken)) {
            report("Could not initialize the local channel manager.");
            running_.store(false);
            return;
        }
        core::ChannelManager channels(access);
        core::ChannelConfig channel;
        channel.id = config.channelId;
        channel.displayName = "PLAYLINK Receiver";
        channel.enabled = true;
        channel.transportRole = config.role;
        channel.endpointAddress = config.host;
        channel.endpointPort = config.port;
        std::string configError;
        if (!channels.AddChannel(channel, configError)) {
            report(configError);
            running_.store(false);
            return;
        }
        access.LockToOperator();

        ingest::SrtIngestEngine ingestEngine(channels);
        pipeline::VideoIngestPipeline pipeline(
            [&ingestEngine, channelId = config.channelId](
                uint8_t* buffer, int capacity, std::string& readError) {
                return ingestEngine.PollPacket(
                    channelId, reinterpret_cast<unsigned char*>(buffer),
                    static_cast<std::size_t>(capacity), readError);
            });
        std::string error;
        report("Starting SRT transport...");
        if (!ingestEngine.StartStream(config, error)) {
            report(error);
            running_.store(false);
            return;
        }

        report(config.role == core::TransportRole::Listener
            ? "SRT listener ready; waiting for a caller."
            : "SRT connection established; probing MPEG-TS video.");

        if (!pipeline.Open(config.channelId, error,
                           [this]() { return stopRequested_.load(); })) {
            report(error);
            std::string stopError;
            ingestEngine.StopStream(config.channelId, stopError);
            running_.store(false);
            return;
        }

        report("Video stream detected; decoding is active.");
        output::NdiOutput ndiOutput;
        output::DeckLinkOutput deckLinkOutput;
        decode::AudioPlaybackQueue audioQueue;
        output::WasapiAudioOutput audioOutput;
        bool audioOutputActive = false;
        bool audioOutputAttempted = false;
        bool audioDiagnosticsReported = false;
        bool videoDiagnosticsReported = false;
        auto audioOutputStartedAt = std::chrono::steady_clock::time_point{};
        bool ndiActive = false;
        bool sdiActive = false;
        bool frameCallbackActive = static_cast<bool>(frameCallback_);
        if (outputConfig.ndiEnabled) {
            std::string ndiError;
            if (ndiOutput.Open(outputConfig.ndiName, ndiError)) {
                ndiActive = true;
                report("NDI output active: " + outputConfig.ndiName);
            } else {
                report("NDI output unavailable: " + ndiError);
            }
        }
        if (outputConfig.sdiEnabled) {
            std::string sdiError;
            if (deckLinkOutput.Open(outputConfig.sdiDevice, sdiError)) {
                sdiActive = true;
                report("DeckLink SDI device opened: " + outputConfig.sdiDevice);
            } else {
                report("DeckLink SDI output unavailable: " + sdiError);
            }
        }
        constexpr int64_t kStartupLeadNs = 250000000;
        constexpr auto kAudioStartupTimeout = std::chrono::seconds(2);
        constexpr std::size_t kMaxStartupBufferedFrames = 256;
        constexpr std::size_t kMaxStartupBufferedBytes = 512U * 1024U * 1024U;
        // 12,000 samples at 48 kHz provide 250 ms of decoded PCM before
        // WASAPI starts. This covers its initial 100 ms buffer plus the
        // first video scheduling interval without priming mostly with silence.
        constexpr std::size_t kMinimumStartupAudioSamples = 12000;
        bool expectAudio = pipeline.HasAudioTrack();
        decode::MediaPresentationScheduler scheduler(true, expectAudio, kStartupLeadNs);
        bool startupPending = true;
        auto startupStartedAt = std::chrono::steady_clock::now();
        using PendingMedia = std::variant<decode::DecodedFrame, decode::DecodedAudioFrame>;
        std::deque<PendingMedia> startupBuffer;
        std::size_t startupBufferedBytes = 0;
        std::size_t startupBufferedAudioSamples = 0;

        const auto monotonicNowNs = []() -> int64_t {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
        };
        const auto presentVideoFrame = [&](const decode::DecodedFrame& frame) {
            if (frame.pixels.empty()) return;
            if (frameCallbackActive) {
                try { frameCallback_(frame); }
                catch (...) {
                    frameCallbackActive = false;
                    report("Preview callback failed; reception will continue without UI frame updates.");
                }
            }
            if (ndiActive) {
                std::string ndiError;
                if (!ndiOutput.SendFrame(frame.AsView(), ndiError)) {
                    report("NDI output stopped: " + ndiError);
                    ndiOutput.Close(); ndiActive = false;
                }
            }
            if (sdiActive) {
                std::string sdiError;
                if (!deckLinkOutput.SendFrame(frame.AsView(), sdiError)) {
                    report("DeckLink SDI output stopped: " + sdiError);
                    deckLinkOutput.Close(); sdiActive = false;
                }
            }
        };
        const auto waitForVideoDeadline = [&](int64_t ptsSamples) -> bool {
            int64_t deadlineNs = 0;
            const bool audioClockMapped = audioOutputActive &&
                audioOutput.GetPresentationDeadline(ptsSamples, deadlineNs);
            if (!audioClockMapped && !scheduler.DeadlineFor(ptsSamples, deadlineNs)) {
                return false;
            }
            const auto deadline = std::chrono::steady_clock::time_point(
                std::chrono::nanoseconds(deadlineNs));
            return decode::WaitUntilPresentationDeadline(
                deadline, [this]() { return stopRequested_.load(); });
        };

        while (!stopRequested_.load()) {
            decode::DecodedFrame frame;
            decode::DecodedAudioFrame audioFrame;
            bool isAudioFrame = false;
            error.clear();
            if (audioOutputActive && !audioDiagnosticsReported &&
                std::chrono::steady_clock::now() - audioOutputStartedAt >=
                    std::chrono::seconds(2)) {
                const auto audioStats = audioQueue.GetStats();
                report("Audio diagnostics after 2 seconds: WASAPI active; aligned samples rendered=" +
                       std::to_string(audioStats.samplesRead) +
                       ", timestamp-discarded=" + std::to_string(audioStats.samplesDiscarded) +
                       ", max-late=" + std::to_string(audioStats.maxLateSamples) +
                       ", max-overlap=" + std::to_string(audioStats.maxOverlapSamples) +
                       ", queued=" + std::to_string(audioStats.queuedSamples) +
                       ", peak PCM level=" + std::to_string(audioStats.peakSampleMagnitude) + ".");
                audioDiagnosticsReported = true;
            }
            if (pipeline.ReadNextMediaFrame(frame, audioFrame, isAudioFrame, error)) {
                if (!isAudioFrame && !videoDiagnosticsReported && !frame.pixels.empty()) {
                    report("Video decode diagnostics: pixel format=" +
                           (frame.pixelFormatName.empty() ? std::string("unknown") : frame.pixelFormatName) +
                           ", color-space=" + std::to_string(frame.colorSpace) +
                           ", color-range=" + std::to_string(frame.colorRange) + ".");
                    videoDiagnosticsReported = true;
                }
                if (startupPending) {
                    const bool hasMediaFrame = isAudioFrame || !frame.pixels.empty();
                    const std::size_t incomingBytes = isAudioFrame
                        ? (audioFrame.samples.size() <=
                               (std::numeric_limits<std::size_t>::max)() / sizeof(float)
                               ? audioFrame.samples.size() * sizeof(float)
                               : (std::numeric_limits<std::size_t>::max)())
                        : frame.pixels.size();
                    const bool bufferLimitWouldBeExceeded = hasMediaFrame &&
                        playlink::decode::StartupBufferWouldExceedLimits(
                            startupBuffer.size(), startupBufferedBytes, incomingBytes,
                            kMaxStartupBufferedFrames, kMaxStartupBufferedBytes);

                    // Observe timestamps even when the incoming frame cannot be
                    // retained. This lets a safe video-only fallback start from
                    // the valid frame that reached the memory/count boundary.
                    if (isAudioFrame) {
                        scheduler.Observe(decode::ScheduledMediaKind::Audio, audioFrame.ptsSamples);
                    } else if (!frame.pixels.empty()) {
                        scheduler.Observe(decode::ScheduledMediaKind::Video, frame.ptsSamples);
                    }

                    const std::size_t incomingAudioSamples =
                        isAudioFrame && audioFrame.sampleCount > 0
                            ? static_cast<std::size_t>(audioFrame.sampleCount) : 0U;
                    const bool audioPrebufferReady = !expectAudio ||
                        decode::HasMinimumAudioPrebuffer(
                            startupBufferedAudioSamples, incomingAudioSamples,
                            kMinimumStartupAudioSamples);
                    decode::MediaSchedulePlan plan;
                    bool ready = scheduler.HasAllExpectedTimestamps() &&
                                 audioPrebufferReady &&
                                 scheduler.TryStart(monotonicNowNs(), plan);
                    const bool audioTimedOut = playlink::decode::ShouldFallbackToVideoOnly(
                        expectAudio,
                        std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now() - startupStartedAt).count(),
                        std::chrono::duration_cast<std::chrono::nanoseconds>(
                            kAudioStartupTimeout).count());
                    const bool degradedByBufferLimit = !ready && expectAudio &&
                                                       bufferLimitWouldBeExceeded;
                    if (!ready && expectAudio &&
                        (audioTimedOut || bufferLimitWouldBeExceeded)) {
                        // Do not let a delayed/missing audio timestamp turn the
                        // bounded startup queue into an unbounded memory wait.
                        // A capacity-triggered fallback is explicitly reported.
                        scheduler = decode::MediaPresentationScheduler(true, false, kStartupLeadNs);
                        for (auto it = startupBuffer.begin(); it != startupBuffer.end();) {
                            if (auto* bufferedVideo = std::get_if<decode::DecodedFrame>(&*it)) {
                                scheduler.Observe(decode::ScheduledMediaKind::Video, bufferedVideo->ptsSamples);
                                ++it;
                            } else {
                                const auto& bufferedAudio = std::get<decode::DecodedAudioFrame>(*it);
                                const std::size_t audioBytes = bufferedAudio.samples.size() * sizeof(float);
                                startupBufferedBytes -= (std::min)(startupBufferedBytes, audioBytes);
                                const std::size_t audioSamples = bufferedAudio.sampleCount > 0
                                    ? static_cast<std::size_t>(bufferedAudio.sampleCount) : 0U;
                                startupBufferedAudioSamples -=
                                    (std::min)(startupBufferedAudioSamples, audioSamples);
                                it = startupBuffer.erase(it);
                            }
                        }
                        if (!isAudioFrame && !frame.pixels.empty()) {
                            scheduler.Observe(decode::ScheduledMediaKind::Video, frame.ptsSamples);
                        }
                        expectAudio = false;
                        ready = scheduler.TryStart(monotonicNowNs(), plan);
                        report(ready
                            ? (degradedByBufferLimit
                                ? "Audio timestamp was delayed; startup memory limit triggered video-only mode for this connection."
                                : "Audio timestamp did not arrive within 2 seconds; starting video-only for this connection.")
                            : "Audio startup was abandoned; waiting for a valid video timestamp.");
                    }

                    bool currentVideoBuffered = false;
                    bool currentAudioBuffered = false;
                    if (!bufferLimitWouldBeExceeded && hasMediaFrame &&
                        !(isAudioFrame && !expectAudio)) {
                        startupBufferedBytes += incomingBytes;
                        if (isAudioFrame) {
                            startupBufferedAudioSamples +=
                                static_cast<std::size_t>(audioFrame.sampleCount);
                            startupBuffer.emplace_back(std::move(audioFrame));
                            currentAudioBuffered = true;
                        } else {
                            startupBuffer.emplace_back(std::move(frame));
                            currentVideoBuffered = true;
                        }
                    }

                    if (!ready && bufferLimitWouldBeExceeded) {
                        error = "A/V startup could not establish a valid video clock before reaching its frame or memory safety limit.";
                        report(error);
                        break;
                    }
                    if (!ready) continue;

                    startupPending = false;
                    report(expectAudio ? "Shared audio/video presentation clock established."
                                       : "Video presentation clock established.");

                    // Prime the bounded PCM queue before starting WASAPI so the
                    // device does not begin with an avoidable initial underrun.
                    if (expectAudio && !audioOutputAttempted) {
                        audioOutputAttempted = true;
                        for (const auto& pending : startupBuffer) {
                            if (const auto* bufferedAudio =
                                    std::get_if<decode::DecodedAudioFrame>(&pending)) {
                                if (!audioQueue.Push(*bufferedAudio)) {
                                    report("A decoded audio block exceeded the playback queue limit and was dropped.");
                                }
                            }
                        }
                        if (isAudioFrame && !currentAudioBuffered &&
                            !audioQueue.Push(audioFrame)) {
                            report("The first decoded audio block exceeded the playback queue limit and was dropped.");
                        }
                        std::string audioError;
                        if (audioQueue.GetStats().queuedSamples > 0 &&
                            audioOutput.Start(audioQueue, plan.mediaAnchorSamples, plan.monotonicAnchorNs, audioError)) {
                            audioOutputActive = true;
                            audioOutputStartedAt = std::chrono::steady_clock::now();
                            audioDiagnosticsReported = false;
                            report("Windows audio playback prepared and scheduled on the shared A/V clock (WASAPI, 48 kHz stereo).");
                        } else {
                            audioQueue.Clear();
                            report("Windows audio playback unavailable; continuing video reception. " +
                                   (audioError.empty() ? std::string("No startup audio samples were queued.")
                                                       : audioError));
                        }
                    }

                    for (const auto& pending : startupBuffer) {
                        if (const auto* bufferedVideo = std::get_if<decode::DecodedFrame>(&pending)) {
                            if (waitForVideoDeadline(bufferedVideo->ptsSamples)) presentVideoFrame(*bufferedVideo);
                        }
                    }
                    startupBuffer.clear();
                    startupBufferedBytes = 0;
                    startupBufferedAudioSamples = 0;
                    if (!isAudioFrame && !frame.pixels.empty() && !currentVideoBuffered) {
                        if (waitForVideoDeadline(frame.ptsSamples)) presentVideoFrame(frame);
                    }
                    continue;
                }
                if (isAudioFrame) {
                    if (audioOutputActive && !audioQueue.Push(audioFrame)) {
                        report("A decoded audio block exceeded the playback queue limit and was dropped.");
                    }
                    if (audioOutputActive && !audioOutput.IsActive()) {
                        audioOutputActive = false;
                        audioQueue.Clear();
                        std::string audioError;
                    if (audioOutput.GetRuntimeError(audioError)) {
                        report("Windows audio output stopped: " + audioError +
                               " Video reception will continue.");
                    } else {
                        report("Windows audio device stopped; video reception will continue.");
                    }
                    }
                    continue;
                }
                if (audioOutputActive && !audioOutput.IsActive()) {
                    audioOutputActive = false;
                    audioQueue.Clear();
                    std::string audioError;
                        if (audioOutput.GetRuntimeError(audioError)) {
                            report("Windows audio output stopped: " + audioError +
                                   " Video reception will continue.");
                        } else {
                            report("Windows audio device stopped; video reception will continue.");
                        }
                }
                if (waitForVideoDeadline(frame.ptsSamples)) presentVideoFrame(frame);
                continue;
            }
            if (stopRequested_.load()) break;
            if (error == "No SRT transport data is available yet.") {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                continue;
            }

            ingest::IngestStatus reconnectStatus;
            if (!ingestEngine.GetStatus(config.channelId, reconnectStatus) ||
                !reconnectStatus.active || !config.reconnect.enabled) {
                if (!error.empty()) report(error);
                break;
            }

            // The demuxer/decoder state belongs to the old transport session.
            // Tear it down before reopening SRT, then probe a fresh MPEG-TS
            // stream and initialize FFmpeg again after the transport returns.
            audioOutput.Stop();
            audioOutputActive = false;
            audioOutputAttempted = false;
            audioQueue.Clear();
            pipeline.Close();
            const int delayMs = (std::max)(0, reconnectStatus.nextRetryDelayMs);
            report("SRT disconnected; retrying in " + std::to_string(delayMs) + " ms.");
            int remainingMs = delayMs;
            while (remainingMs > 0 && !stopRequested_.load()) {
                const int sliceMs = (std::min)(remainingMs, 100);
                std::this_thread::sleep_for(std::chrono::milliseconds(sliceMs));
                remainingMs -= sliceMs;
            }
            if (stopRequested_.load()) break;

            std::string reconnectError;
            if (!ingestEngine.AdvanceReconnect(config.channelId, false, reconnectError)) {
                report(reconnectError.empty() ? "SRT reconnect attempt failed." : reconnectError);
            }
            if (!ingestEngine.GetStatus(config.channelId, reconnectStatus) ||
                !reconnectStatus.active) {
                report(reconnectStatus.lastMessage.empty()
                    ? "SRT reconnection has stopped." : reconnectStatus.lastMessage);
                break;
            }

            // A Caller reconnect can fail while the engine remains active
            // and schedules another retry. Do not probe FFmpeg without a
            // connected transport: doing so would report the same failure a
            // second time and consume two retry attempts per reconnect cycle.
            // Listener mode is intentionally allowed to remain disconnected
            // here; its non-blocking accept loop waits for the next Caller.
            if (config.role == core::TransportRole::Caller &&
                !reconnectStatus.connected) {
                report(reconnectStatus.lastMessage.empty()
                    ? "SRT caller reconnect failed; another attempt is scheduled."
                    : reconnectStatus.lastMessage);
                continue;
            }

            report("SRT transport restored; reopening MPEG-TS decoder...");
            if (!pipeline.Open(config.channelId, error,
                               [this]() { return stopRequested_.load(); })) {
                if (stopRequested_.load()) break;
                std::string pipelineError = error.empty()
                    ? "Could not reopen the MPEG-TS video pipeline." : error;
                std::string stateError;
                ingestEngine.HandleConnectionLost(config.channelId, pipelineError, stateError);
                report(pipelineError);
                continue;
            }
            expectAudio = pipeline.HasAudioTrack();
            scheduler = decode::MediaPresentationScheduler(true, expectAudio, kStartupLeadNs);
            startupPending = true;
            startupStartedAt = std::chrono::steady_clock::now();
            startupBuffer.clear();
            startupBufferedBytes = 0;
            startupBufferedAudioSamples = 0;
            report("Video stream restored; rebuilding the shared A/V presentation clock.");
        }

        audioOutput.Stop();
        audioQueue.Clear();
        ndiOutput.Close();
        deckLinkOutput.Close();
        pipeline.Close();
        std::string stopError;
        ingestEngine.StopStream(config.channelId, stopError);
        report(stopRequested_.load() ? "Reception stopped." : "Reception ended.");
    } catch (const std::exception& ex) {
        report(std::string("Receiver worker exception: ") + ex.what());
    } catch (...) {
        report("Receiver worker stopped after an unknown error.");
    }

    running_.store(false);
}

} // namespace playlink::app
