#include "app/ReceiverWorker.hpp"

#include "core/AccessControl.hpp"
#include "core/ChannelManager.hpp"
#include "core/ChannelProfile.hpp"
#include "ingest/SrtIngestEngine.hpp"
#include "pipeline/VideoIngestPipeline.hpp"
#include "output/OutputDevices.hpp"

#include <chrono>
#include <exception>
#include <utility>

namespace playlink::app {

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
    const auto report = [this](const std::string& message) {
        if (statusCallback_) statusCallback_(message);
    };
    // Always publish a final status after running_ becomes false. The UI uses
    // this notification to re-enable Start after both normal and error exits.
    struct CompletionNotifier {
        std::atomic<bool>& running;
        std::function<void()> notify;
        ~CompletionNotifier() {
            running.store(false);
            if (notify) notify();
        }
    } completion{running_, [this]() {
        if (statusCallback_) statusCallback_("Receiver worker stopped.");
    }};

    try {
        // ChannelManager requires an administrator session to register a
        // channel. This short-lived in-memory bootstrap is never persisted.
        core::AccessControl access("PLAYLINK-runtime-bootstrap");
        if (!access.UnlockAdmin("PLAYLINK-runtime-bootstrap")) {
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
        bool ndiActive = false;
        if (outputConfig.ndiEnabled) {
            std::string ndiError;
            if (ndiOutput.Open(outputConfig.ndiName, ndiError)) {
                ndiActive = true;
                report("NDI output active: " + outputConfig.ndiName);
            } else {
                report("NDI output unavailable: " + ndiError);
            }
        }
        while (!stopRequested_.load()) {
            decode::DecodedFrame frame;
            error.clear();
            if (pipeline.ReadFrame(frame, error)) {
                if (!frame.pixels.empty()) {
                    if (frameCallback_) frameCallback_(frame);
                    if (ndiActive) {
                        std::string ndiError;
                        if (!ndiOutput.SendFrame(frame.AsView(), ndiError)) {
                            report("NDI output stopped: " + ndiError);
                            ndiOutput.Close();
                            ndiActive = false;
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
            if (!error.empty()) report(error);
            break;
        }

        ndiOutput.Close();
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
