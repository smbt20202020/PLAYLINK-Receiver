#include "output/OutputDevices.hpp"

#include <cstring>

#if defined(PLAYLINK_HAS_DECKLINK) && defined(_WIN32)
#include <comdef.h>
#endif

namespace playlink::output {

bool GpuDisplayOutput::Open(const std::string& targetId, std::string& outError) {
    outError.clear();
    if (targetId.empty()) {
        outError = "GPU display target ID is empty.";
        stats_.lastError = outError;
        return false;
    }
    outError = "GPU display output backend is not implemented yet.";
    stats_.lastError = outError;
    return false;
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
    Close();

    if (targetId.empty()) {
        outError = "NDI stream name is empty.";
        stats_.lastError = outError;
        return false;
    }

    stats_.targetId = targetId;
    stats_.kind = OutputKind::Ndi;
    stats_.sdkCompiled = IsSdkCompiled();

#if defined(PLAYLINK_HAS_NDI)
    if (!NDIlib_initialize()) {
        outError = "Failed to initialize NDI runtime library.";
        stats_.lastError = outError;
        return false;
    }
    ndiLibInitialized_ = true;

    NDIlib_send_create_t createDesc{};
    createDesc.p_ndi_name = targetId.c_str();
    createDesc.clock_video = false;
    createDesc.clock_audio = false;

    senderInstance_ = NDIlib_send_create(&createDesc);
    if (senderInstance_ == nullptr) {
        outError = "Failed to create NDI sender instance.";
        stats_.lastError = outError;
        Close();
        return false;
    }
#else
    outError = "NDI SDK is not included in this build.";
    stats_.lastError = outError;
    return false;
#endif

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

#if defined(PLAYLINK_HAS_NDI)
    if (senderInstance_ == nullptr) {
        outError = "NDI sender instance is not available.";
        stats_.lastError = outError;
        return false;
    }
    if (frame.sizeBytes < static_cast<std::size_t>(frame.width) * static_cast<std::size_t>(frame.height) * 4) {
        outError = "NDI frame buffer is smaller than the declared BGRA dimensions.";
        stats_.lastError = outError;
        return false;
    }
    {
        NDIlib_video_frame_v2_t videoFrame{};
        videoFrame.xres = frame.width;
        videoFrame.yres = frame.height;
        videoFrame.FourCC = NDIlib_FourCC_type_BGRA;
        videoFrame.frame_rate_N = frame.fpsNum;
        videoFrame.frame_rate_D = frame.fpsDen;
        videoFrame.line_stride_in_bytes = frame.width * 4;
        videoFrame.p_data = const_cast<uint8_t*>(frame.data);
        NDIlib_send_send_video_v2(senderInstance_, &videoFrame);
    }
#else
    outError = "NDI SDK is not included in this build.";
    stats_.lastError = outError;
    return false;
#endif

    ++stats_.framesSent;
    return true;
}

void NdiOutput::Close() {
    stats_.active = false;
#if defined(PLAYLINK_HAS_NDI)
    if (senderInstance_ != nullptr) {
        NDIlib_send_destroy(senderInstance_);
        senderInstance_ = nullptr;
    }
    if (ndiLibInitialized_) {
        NDIlib_destroy();
        ndiLibInitialized_ = false;
    }
#else
    senderInstance_ = nullptr;
#endif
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
    Close();

    if (targetId.empty()) {
        outError = "DeckLink device identifier is empty.";
        stats_.lastError = outError;
        return false;
    }

    stats_.targetId = targetId;
    stats_.kind = OutputKind::DeckLink;
    stats_.sdkCompiled = IsSdkCompiled();

#if defined(PLAYLINK_HAS_DECKLINK) && defined(_WIN32)
    IDeckLinkIterator* iterator = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_CDeckLinkIterator,
                                  nullptr,
                                  CLSCTX_ALL,
                                  IID_IDeckLinkIterator,
                                  reinterpret_cast<void**>(&iterator));
    if (FAILED(hr) || iterator == nullptr) {
        outError = "Failed to instantiate DeckLink iterator (check Desktop Video driver).";
        stats_.lastError = outError;
        return false;
    }

    IDeckLink* candidate = nullptr;
    while (iterator->Next(&candidate) == S_OK) {
        BSTR bstrName = nullptr;
        if (candidate->GetDisplayName(&bstrName) == S_OK && bstrName != nullptr) {
            _bstr_t wrapped(bstrName);
            const std::string devName = static_cast<const char*>(wrapped);
            SysFreeString(bstrName);
            if (targetId == "0" || devName.find(targetId) != std::string::npos) {
                deckLinkDevice_ = candidate;
                break;
            }
        }
        candidate->Release();
    }
    iterator->Release();

    if (deckLinkDevice_ == nullptr) {
        outError = "Requested DeckLink device was not found.";
        stats_.lastError = outError;
        Close();
        return false;
    }

    if (FAILED(deckLinkDevice_->QueryInterface(IID_IDeckLinkOutput,
                                               reinterpret_cast<void**>(&deckLinkOutput_))) ||
        deckLinkOutput_ == nullptr) {
        outError = "DeckLink device does not expose IDeckLinkOutput.";
        stats_.lastError = outError;
        Close();
        return false;
    }
#endif

    outError = "DeckLink frame scheduling is not implemented; refusing to report an active output.";
    stats_.lastError = outError;
    Close();
    return false;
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

#if defined(PLAYLINK_HAS_DECKLINK) && defined(_WIN32)
    if (deckLinkOutput_ != nullptr) {
        IDeckLinkMutableVideoFrame* dlFrame = nullptr;
        const BMDFrameFlags flags = bmdFrameFlagDefault;
        if (SUCCEEDED(deckLinkOutput_->CreateVideoFrame(frame.width,
                                                        frame.height,
                                                        frame.width * 4,
                                                        bmdFormat8BitBGRA,
                                                        flags,
                                                        &dlFrame)) &&
            dlFrame != nullptr) {
            void* dstBytes = nullptr;
            if (SUCCEEDED(dlFrame->GetBytes(&dstBytes)) && dstBytes != nullptr) {
                const std::size_t copyBytes = static_cast<std::size_t>(frame.width * frame.height * 4);
                const std::size_t toCopy = frame.sizeBytes < copyBytes ? frame.sizeBytes : copyBytes;
                std::memcpy(dstBytes, frame.data, toCopy);
            }
            dlFrame->Release();
        }
    }
#endif

    outError = "DeckLink frame scheduling is not implemented.";
    stats_.lastError = outError;
    return false;
}

void DeckLinkOutput::Close() {
    stats_.active = false;
#if defined(PLAYLINK_HAS_DECKLINK)
    if (deckLinkOutput_ != nullptr) {
        deckLinkOutput_->Release();
        deckLinkOutput_ = nullptr;
    }
    if (deckLinkDevice_ != nullptr) {
        deckLinkDevice_->Release();
        deckLinkDevice_ = nullptr;
    }
#else
    deviceInstance_ = nullptr;
#endif
}

} // namespace playlink::output
