#pragma once

#include "decode/AudioPlaybackQueue.hpp"

#include <atomic>
#include <cstdint>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

namespace playlink::output {

// Windows shared-mode audio renderer. The render thread owns all WASAPI/COM
// interfaces; callers only feed the thread-safe decoded PCM queue.
class WasapiAudioOutput {
public:
    WasapiAudioOutput() = default;
    ~WasapiAudioOutput();
    WasapiAudioOutput(const WasapiAudioOutput&) = delete;
    WasapiAudioOutput& operator=(const WasapiAudioOutput&) = delete;

    bool Start(decode::AudioPlaybackQueue& queue, int64_t mediaAnchorSamples, int64_t startAtMonotonicNs, std::string& outError);
    void Stop();
    bool IsActive() const noexcept { return active_.load(); }
    bool GetRuntimeError(std::string& outError) const;

private:
    void Run(decode::AudioPlaybackQueue& queue, int64_t mediaAnchorSamples, int64_t startAtMonotonicNs) noexcept;
    void PublishStartup(bool success, const std::string& error);
    void PublishRuntimeError(const std::string& error);

    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> active_{false};
    std::thread thread_;
    std::mutex startupMutex_;
    std::condition_variable startupCondition_;
    bool startupComplete_ = false;
    bool startupSucceeded_ = false;
    std::string startupError_;
    mutable std::mutex runtimeErrorMutex_;
    std::string runtimeError_;
};

} // namespace playlink::output
