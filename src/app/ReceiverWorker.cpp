#include "app/ReceiverWorker.hpp"

#include "core/AccessControl.hpp"
#include "core/ChannelManager.hpp"
#include "core/ChannelProfile.hpp"
#include "ingest/SrtIngestEngine.hpp"
#include "pipeline/VideoIngestPipeline.hpp"
#include "output/OutputDevices.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <random>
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
    // Always publish a final status after running_ becomes false. The UI uses
    // this notification to re-enable Start after both normal and error exits.
    struct CompletionNotifier {
        std::atomic<bool>& running;
        std::function<void()> notify;
        ~CompletionNotifier() noexcept {
            running.store(false);
            try {
                if (notify) notify();
            } catch (...) {
                // Destructors must not propagate callback exceptions.
            }
        }
    } completion{running_, [report]() {
        report("Receiver worker stopped.");
    }};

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
        pipeline::VideoIngestPipeline pipeline(ingestEngine);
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
        while (!stopRequested_.load()) {
            decode::DecodedFrame frame;
            decode::DecodedAudioFrame audioFrame;
            bool isAudioFrame = false;
            error.clear();
            if (pipeline.ReadNextMediaFrame(frame, audioFrame, isAudioFrame, error)) {
                // Consume and decode audio in the same ordered demux loop as video.
                // Audio output-device scheduling is a separate follow-up; never let
                // unconsumed audio packets accumulate in the demuxer's bounded queue.
                if (isAudioFrame) continue;
                if (!frame.pixels.empty()) {
                    if (frameCallbackActive) {
                        try {
                            frameCallback_(frame);
                        } catch (...) {
                            frameCallbackActive = false;
                            report("Preview callback failed; reception will continue without UI frame updates.");
                        }
                    }
                    if (ndiActive) {
                        std::string ndiError;
                        if (!ndiOutput.SendFrame(frame.AsView(), ndiError)) {
                            report("NDI output stopped: " + ndiError);
                            ndiOutput.Close();
                            ndiActive = false;
                        }
                    }
                    if (sdiActive) {
                        std::string sdiError;
                        if (!deckLinkOutput.SendFrame(frame.AsView(), sdiError)) {
                            report("DeckLink SDI output stopped: " + sdiError);
                            deckLinkOutput.Close();
                            sdiActive = false;
                        }
                    }
                }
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
            report("Video stream restored; decoding is active.");
        }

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
