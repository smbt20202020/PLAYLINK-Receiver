#pragma once

#include "output/OutputDevice.hpp"

#include <atomic>
#include <deque>
#include <mutex>

#include <cstdint>
#include <string>
#include <vector>

#if defined(PLAYLINK_HAS_NDI)
#include <Processing.NDI.Lib.h>
#endif

#if defined(PLAYLINK_HAS_DECKLINK)
#include "DeckLinkAPI.h"
#endif

namespace playlink::output {

class GpuDisplayOutput final : public IOutputDevice {
public:
    OutputKind Kind() const override { return OutputKind::GpuDisplay; }
    bool Open(const std::string& targetId, std::string& outError) override;
    bool SendFrame(const VideoFrameView& frame, std::string& outError) override;
    void Close() override;
    bool IsSdkCompiled() const override { return false; }
    OutputStats GetStats() const override { return stats_; }

private:
    OutputStats stats_;
};

class NdiOutput final : public IOutputDevice {
public:
    ~NdiOutput() override;
    OutputKind Kind() const override { return OutputKind::Ndi; }
    bool Open(const std::string& targetId, std::string& outError) override;
    bool SendFrame(const VideoFrameView& frame, std::string& outError) override;
    void Close() override;
    bool IsSdkCompiled() const override;
    OutputStats GetStats() const override { return stats_; }

private:
    OutputStats stats_;
#if defined(PLAYLINK_HAS_NDI)
    bool ndiLibInitialized_ = false;
    NDIlib_send_instance_t senderInstance_ = nullptr;
#else
    void* senderInstance_ = nullptr;
#endif
};

class DeckLinkOutput final : public IOutputDevice {
public:
    ~DeckLinkOutput() override;
    static bool EnumerateDevices(std::vector<std::string>& devices, std::string& outError);
    OutputKind Kind() const override { return OutputKind::DeckLink; }
    bool Open(const std::string& targetId, std::string& outError) override;
    bool SendFrame(const VideoFrameView& frame, std::string& outError) override;
    void Close() override;
    bool IsSdkCompiled() const override;
    OutputStats GetStats() const override { return stats_; }

private:
    OutputStats stats_;
#if defined(PLAYLINK_HAS_DECKLINK)
    IDeckLink* deckLinkDevice_ = nullptr;
    IDeckLinkOutput* deckLinkOutput_ = nullptr;
    bool comNeedsUninitialize_ = false;
    BMDDisplayMode displayMode_ = bmdModeUnknown;
    bool videoOutputEnabled_ = false;
    bool scheduledPlaybackStarted_ = false;
    BMDTimeValue scheduleFrameDuration_ = 0;
    BMDTimeScale scheduleTimeScale_ = 0;
    BMDTimeValue nextDisplayTime_ = 0;
    unsigned int scheduledFrameCount_ = 0;
    IDeckLinkVideoOutputCallback* frameCompletionCallback_ = nullptr;
    std::deque<IDeckLinkMutableVideoFrame*> pendingFrames_;
    std::mutex scheduleMutex_;
    std::string schedulerError_;
    std::atomic<bool> shuttingDown_{false};

#else
    void* deviceInstance_ = nullptr;
#endif
    void PumpScheduledFrames();
};

} // namespace playlink::output
