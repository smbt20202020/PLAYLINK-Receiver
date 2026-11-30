#pragma once

#include "output/OutputDevice.hpp"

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
    OutputKind Kind() const override { return OutputKind::Ndi; }
    bool IsSdkCompiled() const override;
    bool Open(const std::string& targetId, std::string& outError) override;
    bool SendFrame(const VideoFrameView& frame, std::string& outError) override;
    void Close() override;
    OutputStats GetStats() const override { return stats_; }

private:
    OutputStats stats_;
    void* senderInstance_ = nullptr;
};

class DeckLinkOutput final : public IOutputDevice {
public:
    OutputKind Kind() const override { return OutputKind::DeckLink; }
    bool IsSdkCompiled() const override;
    bool Open(const std::string& targetId, std::string& outError) override;
    bool SendFrame(const VideoFrameView& frame, std::string& outError) override;
    void Close() override;
    OutputStats GetStats() const override { return stats_; }

private:
    OutputStats stats_;
    void* deviceInstance_ = nullptr;
};

} // namespace playlink::output
