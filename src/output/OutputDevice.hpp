#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>

namespace playlink::output {

enum class OutputKind {
    GpuDisplay,
    Ndi,
    DeckLink
};

struct VideoFrameView {
    const uint8_t* data = nullptr;
    std::size_t sizeBytes = 0;
    int width = 1920;
    int height = 1080;
    int fpsNum = 60;
    int fpsDen = 1;
    uint64_t pts = 0;
    int64_t ptsSamples = (std::numeric_limits<int64_t>::min)();
};

struct OutputStats {
    std::string targetId;
    OutputKind kind = OutputKind::GpuDisplay;
    bool active = false;
    bool sdkCompiled = false;
    uint64_t framesSent = 0;
    std::string lastError;
};

class IOutputDevice {
public:
    virtual ~IOutputDevice() = default;
    virtual OutputKind Kind() const = 0;
    virtual bool IsSdkCompiled() const = 0;
    virtual bool Open(const std::string& targetId, std::string& outError) = 0;
    virtual bool SendFrame(const VideoFrameView& frame, std::string& outError) = 0;
    virtual void Close() = 0;
    virtual OutputStats GetStats() const = 0;
};

} // namespace playlink::output
