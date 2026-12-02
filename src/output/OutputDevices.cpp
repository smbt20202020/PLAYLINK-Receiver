#include "output/OutputDevices.hpp"

#include <cstring>
#include <vector>
#include <string>
#include <utility>
#include <limits>

#if defined(PLAYLINK_HAS_DECKLINK) && defined(_WIN32)
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#endif

namespace playlink::output {

#if defined(PLAYLINK_HAS_DECKLINK) && defined(_WIN32)
namespace {
std::string BstrToUtf8(BSTR value) {
    if (value == nullptr) return {};
    const int chars = static_cast<int>(SysStringLen(value));
    if (chars <= 0) return {};
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, value, chars,
                                          nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return {};
    std::string result(static_cast<std::size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value, chars, result.data(),
                        bytes, nullptr, nullptr);
    return result;
}
} // namespace
#endif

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
}

bool GpuDisplayOutput::SendFrame(const VideoFrameView& frame, std::string& outError) {
    outError.clear();
    if (!stats_.active) {
        outError = "GPU display output is not active.";
        stats_.lastError = outError;
        return false;
    }
    (void)frame;
    outError = "GPU display output backend is not implemented yet.";
    stats_.lastError = outError;
    return false;
}

void GpuDisplayOutput::Close() {
    stats_.active = false;
}

NdiOutput::~NdiOutput() {
    Close();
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
    if (frame.width <= 0 || frame.height <= 0 ||
        frame.width > (std::numeric_limits<int>::max)() / 4 ||
        frame.fpsNum <= 0 || frame.fpsDen <= 0) {
        outError = "NDI frame dimensions or frame rate are invalid.";
        stats_.lastError = outError;
        return false;
    }
    const std::size_t width = static_cast<std::size_t>(frame.width);
    const std::size_t height = static_cast<std::size_t>(frame.height);
    const std::size_t maxSize = (std::numeric_limits<std::size_t>::max)();
    if (height > maxSize / width || width * height > maxSize / 4) {
        outError = "NDI frame dimensions exceed the supported buffer size.";
        stats_.lastError = outError;
        return false;
    }
    const std::size_t requiredBytes = width * height * 4;
    if (frame.sizeBytes < requiredBytes) {
        outError = "NDI frame buffer is smaller than the declared BGRA dimensions.";
        stats_.lastError = outError;
        return false;
    }

#if defined(PLAYLINK_HAS_NDI)
    if (senderInstance_ == nullptr) {
        outError = "NDI sender instance is not available.";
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

DeckLinkOutput::~DeckLinkOutput() {
    Close();
}

bool DeckLinkOutput::EnumerateDevices(std::vector<std::string>& devices, std::string& outError) {
    devices.clear();
    outError.clear();
#if defined(PLAYLINK_HAS_DECKLINK) && defined(_WIN32)
    const HRESULT initResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool shouldUninitialize = initResult == S_OK || initResult == S_FALSE;
    if (FAILED(initResult) && initResult != RPC_E_CHANGED_MODE) {
        outError = "Could not initialize COM for DeckLink discovery.";
        return false;
    }

    IDeckLinkIterator* iterator = nullptr;
    const HRESULT createResult = CoCreateInstance(
        CLSID_CDeckLinkIterator, nullptr, CLSCTX_ALL, IID_IDeckLinkIterator,
        reinterpret_cast<void**>(&iterator));
    if (FAILED(createResult) || iterator == nullptr) {
        if (shouldUninitialize) CoUninitialize();
        outError = "DeckLink iterator is unavailable. Install the Blackmagic Desktop Video driver.";
        return false;
    }

    IDeckLink* device = nullptr;
    while (iterator->Next(&device) == S_OK) {
        BSTR displayName = nullptr;
        if (device->GetDisplayName(&displayName) == S_OK && displayName != nullptr) {
            const int chars = SysStringLen(displayName);
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, displayName, chars,
                                                   nullptr, 0, nullptr, nullptr);
            if (bytes > 0) {
                std::string name(static_cast<std::size_t>(bytes), '\0');
                WideCharToMultiByte(CP_UTF8, 0, displayName, chars, name.data(),
                                    bytes, nullptr, nullptr);
                devices.push_back(std::move(name));
            }
            SysFreeString(displayName);
        }
        device->Release();
        device = nullptr;
    }
    iterator->Release();
    if (shouldUninitialize) CoUninitialize();
    if (devices.empty()) {
        outError = "No DeckLink devices were detected by the installed driver.";
        return false;
    }
    return true;
#else
    outError = "DeckLink SDK support is not included in this build.";
    return false;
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
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE) {
        outError = "Could not initialize COM on the DeckLink output thread.";
        stats_.lastError = outError;
        return false;
    }
    comNeedsUninitialize_ = comResult == S_OK || comResult == S_FALSE;

    IDeckLinkIterator* iterator = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_CDeckLinkIterator,
                                  nullptr,
                                  CLSCTX_ALL,
                                  IID_IDeckLinkIterator,
                                  reinterpret_cast<void**>(&iterator));
    if (FAILED(hr) || iterator == nullptr) {
        outError = "Failed to instantiate DeckLink iterator (check Desktop Video driver).";
        stats_.lastError = outError;
        Close();
        return false;
    }

    IDeckLink* candidate = nullptr;
    while (iterator->Next(&candidate) == S_OK) {
        BSTR bstrName = nullptr;
        if (candidate->GetDisplayName(&bstrName) == S_OK && bstrName != nullptr) {
            const std::string devName = BstrToUtf8(bstrName);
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
    stats_.active = true;
    stats_.lastError.clear();
    return true;
#else
    outError = "DeckLink SDK support is not included in this build.";
    stats_.lastError = outError;
    return false;
#endif
}

bool DeckLinkOutput::SendFrame(const VideoFrameView& frame, std::string& outError) {
    outError.clear();
#if defined(PLAYLINK_HAS_DECKLINK) && defined(_WIN32)
    if (!stats_.active || deckLinkOutput_ == nullptr) {
        outError = "DeckLink output is not open.";
        stats_.lastError = outError;
        return false;
    }
#endif
    if (frame.data == nullptr || frame.width <= 0 || frame.height <= 0 ||
        frame.fpsNum <= 0 || frame.fpsDen <= 0) {
        outError = "DeckLink frame dimensions, rate, or buffer are invalid.";
        stats_.lastError = outError;
        return false;
    }
    const std::size_t width = static_cast<std::size_t>(frame.width);
    const std::size_t height = static_cast<std::size_t>(frame.height);
    const std::size_t maxSize = (std::numeric_limits<std::size_t>::max)();
    if (height > maxSize / width || width * height > maxSize / 4 ||
        frame.sizeBytes < width * height * 4 ||
        frame.width > (std::numeric_limits<int>::max)() / 4) {
        outError = "DeckLink BGRA frame buffer size is invalid.";
        stats_.lastError = outError;
        return false;
    }

#if defined(PLAYLINK_HAS_DECKLINK) && defined(_WIN32)
    if (!videoOutputEnabled_) {
        IDeckLinkDisplayModeIterator* modeIterator = nullptr;
        HRESULT hr = deckLinkOutput_->GetDisplayModeIterator(&modeIterator);
        if (FAILED(hr) || modeIterator == nullptr) {
            outError = "Could not enumerate DeckLink output modes.";
            stats_.lastError = outError;
            return false;
        }

        IDeckLinkDisplayMode* candidate = nullptr;
        IDeckLinkDisplayMode* selected = nullptr;
        long long bestRateError = (std::numeric_limits<long long>::max)();
        while (modeIterator->Next(&candidate) == S_OK) {
            if (candidate->GetWidth() == frame.width &&
                candidate->GetHeight() == frame.height) {
                BMDTimeValue duration = 0;
                BMDTimeScale timeScale = 0;
                if (SUCCEEDED(candidate->GetFrameRate(&duration, &timeScale)) &&
                    duration > 0 && timeScale > 0) {
                    const long long lhs = static_cast<long long>(timeScale) * frame.fpsDen;
                    const long long rhs = static_cast<long long>(duration) * frame.fpsNum;
                    const long long rateError = lhs > rhs ? lhs - rhs : rhs - lhs;
                    if (rateError < bestRateError) {
                        if (selected) selected->Release();
                        selected = candidate;
                        selected->AddRef();
                        bestRateError = rateError;
                    }
                }
            }
            candidate->Release();
            candidate = nullptr;
        }
        modeIterator->Release();

        if (!selected) {
            outError = "No DeckLink output mode matches the incoming video dimensions.";
            stats_.lastError = outError;
            return false;
        }

        displayMode_ = selected->GetDisplayMode();
        selected->Release();
        hr = deckLinkOutput_->EnableVideoOutput(displayMode_, bmdVideoOutputFlagDefault);
        if (FAILED(hr)) {
            outError = "DeckLink could not enable the selected video output mode.";
            stats_.lastError = outError;
            displayMode_ = bmdModeUnknown;
            return false;
        }
        videoOutputEnabled_ = true;
    }

    IDeckLinkMutableVideoFrame* outputFrame = nullptr;
    const int rowBytes = frame.width * 4;
    HRESULT hr = deckLinkOutput_->CreateVideoFrame(
        frame.width, frame.height, rowBytes, bmdFormat8BitBGRA,
        bmdFrameFlagDefault, &outputFrame);
    if (FAILED(hr) || outputFrame == nullptr) {
        outError = "DeckLink could not allocate an output video frame.";
        stats_.lastError = outError;
        return false;
    }

    void* destination = nullptr;
    hr = outputFrame->GetBytes(&destination);
    if (FAILED(hr) || destination == nullptr) {
        outputFrame->Release();
        outError = "Could not access the DeckLink output frame buffer.";
        stats_.lastError = outError;
        return false;
    }

    std::memcpy(destination, frame.data, width * height * 4);
    hr = deckLinkOutput_->DisplayVideoFrameSync(outputFrame);
    outputFrame->Release();
    if (FAILED(hr)) {
        outError = "DeckLink synchronous video output failed.";
        stats_.lastError = outError;
        return false;
    }

    ++stats_.framesSent;
    stats_.lastError.clear();
    return true;
#else
    outError = "DeckLink SDK support is not included in this build.";
    stats_.lastError = outError;
    return false;
#endif
}

void DeckLinkOutput::Close() {
    stats_.active = false;
#if defined(PLAYLINK_HAS_DECKLINK)
    if (deckLinkOutput_ != nullptr) {
        if (videoOutputEnabled_) {
            deckLinkOutput_->DisableVideoOutput();
            videoOutputEnabled_ = false;
            displayMode_ = bmdModeUnknown;
        }
        deckLinkOutput_->Release();
        deckLinkOutput_ = nullptr;
    }
    if (deckLinkDevice_ != nullptr) {
        deckLinkDevice_->Release();
        deckLinkDevice_ = nullptr;
    }
    if (comNeedsUninitialize_) {
        CoUninitialize();
        comNeedsUninitialize_ = false;
    }
#else
    deviceInstance_ = nullptr;
#endif
}

} // namespace playlink::output
