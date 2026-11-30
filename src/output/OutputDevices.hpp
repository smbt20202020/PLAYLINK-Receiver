#pragma once

#include "output/OutputDevice.hpp"

#if defined(PLAYLINK_HAS_NDI)
#include <Processing.NDI.Lib.h>
#endif

#if defined(PLAYLINK_HAS_DECKLINK)
#include <DeckLinkAPI.h>
#endif

namespace playlink::output {

class GpuDisplayOutput final : public IOutputDevice {
public:
OutputKind Kind() const override { return OutputKind::GpuDisplay; }
bool IsSdkCompiled() const override { return true; }
bool Open(const std::string& targetId, std::string& outError) override;
bool SendFrame(const VideoFrameView& frame, std::string& outError) override;
void Close() override;
OutputStats GetStats() const override { return stats_; }

private:
OutputStats stats_;
};

class NdiOutput final : public IOutputDevice {
public:
~NdiOutput() override { Close(); }
OutputKind Kind() const override { return OutputKind::Ndi; }
bool IsSdkCompiled() const override;
bool Open(const std::string& targetId, std::string& outError) override;
bool SendFrame(const VideoFrameView& frame, std::string& outError) override;
void Close() override;
OutputStats GetStats() const override { return stats_; }

private:
OutputStats stats_;
#if defined(PLAYLINK_HAS_NDI)
NDIlib_send_instance_t senderInstance_ = nullptr;
bool ndiLibInitialized_ = false;
#else
void* senderInstance_ = nullptr;
#endif
};

class DeckLinkOutput final : public IOutputDevice {
public:
~DeckLinkOutput() override { Close(); }
OutputKind Kind() const override { return OutputKind::DeckLink; }
bool IsSdkCompiled() const override;
bool Open(const std::string& targetId, std::string& outError) override;
bool SendFrame(const VideoFrameView& frame, std::string& outError) override;
void Close() override;
OutputStats GetStats() const override { return stats_; }

private:
OutputStats stats_;
#if defined(PLAYLINK_HAS_DECKLINK)
IDeckLink* deckLinkDevice_ = nullptr;
IDeckLinkOutput* deckLinkOutput_ = nullptr;
#else
void* deviceInstance_ = nullptr;
#endif
};

} // namespace playlink::output
