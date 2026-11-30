#include "output/OutputDevices.hpp"

namespace playlink::output {

bool GpuDisplayOutput::Open(const std::string& targetId, std::string& outError) {
    outError.clear();
    if (targetId.empty()) {
        outError = "GPU display target ID is empty.";
        stats_.lastError = outError;
        return false;
    }
    stats_.targetId = targetId;
    stats_.kind = OutputKind::GpuDisplay;
    stats_.sdkCompiled = IsSdkCompiled();
    stats_.active = true;
    stats_.lastError.clear();
    return true;
}

bool GpuDisplayOutput::SendFrame(const VideoFrameView& frame, std::string& outError) {
    outError.clear();
    if (!stats_.active) {
        outError = "GPU display output is not active.";
        stats_.lastError = outError;
        return false;
    }
    if (frame.data == nullptr || frame.sizeBytes == 0) {
        outError = "Empty video frame passed to GPU output.";
        stats_.lastError = outError;
        return false;
    }
    ++stats_.framesSent;
    return true;
}

void GpuDisplayOutput::Close() {
    stats_.active = false;
}

bool NdiOutput::IsSdkCompiled() const {
#if defined(PLAYLINK_HAS_NDI)
    return true;
#else
    return false;
#endif
}

bool NdiOutput::Open(const std::string& targetId, std::string& outError) {
    outError.clear();
    if (targetId.empty()) {
        outError = "NDI stream name is empty.";
        stats_.lastError = outError;
        return false;
    }
    stats_.targetId = targetId;
    stats_.kind = OutputKind::Ndi;
    stats_.sdkCompiled = IsSdkCompiled();
    stats_.active = true;
    stats_.lastError.clear();
    return true;
}

bool NdiOutput::SendFrame(const VideoFrameView& frame, std::string& outError) {
    outError.clear();
    if (!stats_.active) {
        outError = "NDI output is not active.";
        stats_.lastError = outError;
        return false;
    }
    if (frame.data == nullptr || frame.sizeBytes == 0) {
        outError = "Empty video frame passed to NDI output.";
        stats_.lastError = outError;
        return false;
    }
    ++stats_.framesSent;
    return true;
}

void NdiOutput::Close() {
    stats_.active = false;
    senderInstance_ = nullptr;
}

bool DeckLinkOutput::IsSdkCompiled() const {
#if defined(PLAYLINK_HAS_DECKLINK)
    return true;
#else
    return false;
#endif
}

bool DeckLinkOutput::Open(const std::string& targetId, std::string& outError) {
    outError.clear();
    if (targetId.empty()) {
        outError = "DeckLink device identifier is empty.";
        stats_.lastError = outError;
        return false;
    }
    stats_.targetId = targetId;
    stats_.kind = OutputKind::DeckLink;
    stats_.sdkCompiled = IsSdkCompiled();
    stats_.active = true;
    stats_.lastError.clear();
    return true;
}

bool DeckLinkOutput::SendFrame(const VideoFrameView& frame, std::string& outError) {
    outError.clear();
    if (!stats_.active) {
        outError = "DeckLink output is not active.";
        stats_.lastError = outError;
        return false;
    }
    if (frame.data == nullptr || frame.sizeBytes == 0) {
        outError = "Empty video frame passed to DeckLink output.";
        stats_.lastError = outError;
        return false;
    }
    ++stats_.framesSent;
    return true;
}

void DeckLinkOutput::Close() {
    stats_.active = false;
    deviceInstance_ = nullptr;
}

} // namespace playlink::output
