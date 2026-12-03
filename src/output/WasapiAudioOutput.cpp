#include "output/WasapiAudioOutput.hpp"

#ifdef _WIN32

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <ksmedia.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace playlink::output {
namespace {

template <typename T>
void SafeRelease(T*& value) noexcept {
    if (value) {
        value->Release();
        value = nullptr;
    }
}

} // namespace

WasapiAudioOutput::~WasapiAudioOutput() {
    Stop();
}

bool WasapiAudioOutput::Start(decode::AudioPlaybackQueue& queue, int64_t mediaAnchorSamples, int64_t startAtMonotonicNs, std::string& outError) {
    outError.clear();
    Stop();
    {
        std::lock_guard<std::mutex> lock(startupMutex_);
        startupComplete_ = false;
        startupSucceeded_ = false;
        startupError_.clear();
    }
    stopRequested_.store(false);
    active_.store(false);
    ClearAudioClock();
    {
        std::lock_guard<std::mutex> lock(runtimeErrorMutex_);
        runtimeError_.clear();
    }
    try {
        thread_ = std::thread(&WasapiAudioOutput::Run, this, std::ref(queue), mediaAnchorSamples, startAtMonotonicNs);
    } catch (...) {
        outError = "Could not create the Windows audio render thread.";
        return false;
    }

    std::unique_lock<std::mutex> lock(startupMutex_);
    startupCondition_.wait(lock, [this]() { return startupComplete_; });
    const bool succeeded = startupSucceeded_;
    outError = startupError_;
    lock.unlock();
    if (!succeeded) {
        if (thread_.joinable()) thread_.join();
        return false;
    }
    return true;
}

void WasapiAudioOutput::Stop() {
    stopRequested_.store(true);
    if (thread_.joinable()) thread_.join();
    active_.store(false);
    ClearAudioClock();
}

bool WasapiAudioOutput::GetRuntimeError(std::string& outError) const {
    std::lock_guard<std::mutex> lock(runtimeErrorMutex_);
    outError = runtimeError_;
    return !outError.empty();
}

bool WasapiAudioOutput::GetPresentationDeadline(
    int64_t ptsSamples, int64_t& deadlineSteadyNs) const {
    decode::AudioClockSnapshot snapshot;
    {
        std::lock_guard<std::mutex> lock(audioClockMutex_);
        snapshot = audioClockSnapshot_;
    }
    if (snapshot.deviceFrequency == 0 || snapshot.qpcFrequency == 0 ||
        snapshot.qpcPosition100ns == 0 || snapshot.publishedSteadyNs <= 0) return false;

    const int64_t steadyNowNs =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    if (steadyNowNs < snapshot.publishedSteadyNs ||
        steadyNowNs - snapshot.publishedSteadyNs > 500000000LL) {
        return false;
    }

    LARGE_INTEGER qpcNow{};
    if (!QueryPerformanceCounter(&qpcNow) || qpcNow.QuadPart < 0) return false;
    return decode::TryMapAudioClockDeadline(
        snapshot, ptsSamples, static_cast<uint64_t>(qpcNow.QuadPart),
        steadyNowNs, deadlineSteadyNs);
}

void WasapiAudioOutput::PublishAudioClock(
    const decode::AudioClockSnapshot& snapshot) {
    std::lock_guard<std::mutex> lock(audioClockMutex_);
    audioClockSnapshot_ = snapshot;
}

void WasapiAudioOutput::ClearAudioClock() {
    std::lock_guard<std::mutex> lock(audioClockMutex_);
    audioClockSnapshot_ = {};
}

void WasapiAudioOutput::PublishRuntimeError(const std::string& error) {
    std::lock_guard<std::mutex> lock(runtimeErrorMutex_);
    runtimeError_ = error;
}

void WasapiAudioOutput::PublishStartup(bool success, const std::string& error) {
    {
        std::lock_guard<std::mutex> lock(startupMutex_);
        startupSucceeded_ = success;
        startupError_ = error;
        startupComplete_ = true;
    }
    startupCondition_.notify_all();
}

void WasapiAudioOutput::Run(decode::AudioPlaybackQueue& queue, int64_t mediaAnchorSamples, int64_t startAtMonotonicNs) noexcept {
    HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(comResult)) {
        PublishStartup(false, "Could not initialize COM for Windows audio output.");
        return;
    }

    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioClient* audioClient = nullptr;
    IAudioRenderClient* renderClient = nullptr;
    IAudioClock* audioClock = nullptr;
    UINT64 audioClockFrequency = 0;
    LARGE_INTEGER qpcFrequency{};
    HANDLE renderEvent = nullptr;
    bool clientStarted = false;

    const auto cleanup = [&]() noexcept {
        if (clientStarted && audioClient) audioClient->Stop();
        ClearAudioClock();
        SafeRelease(audioClock);
        SafeRelease(renderClient);
        SafeRelease(audioClient);
        SafeRelease(device);
        SafeRelease(enumerator);
        if (renderEvent) {
            CloseHandle(renderEvent);
            renderEvent = nullptr;
        }
        active_.store(false);
        CoUninitialize();
    };

    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  IID_PPV_ARGS(&enumerator));
    if (SUCCEEDED(hr)) {
        hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    }
    if (SUCCEEDED(hr)) {
        hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                              reinterpret_cast<void**>(&audioClient));
    }
    if (FAILED(hr) || !audioClient) {
        PublishStartup(false, "No usable default Windows playback device was found.");
        cleanup();
        return;
    }

    WAVEFORMATEXTENSIBLE format{};
    format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    format.Format.nChannels = 2;
    format.Format.nSamplesPerSec = 48000;
    format.Format.wBitsPerSample = 32;
    format.Format.nBlockAlign = 8;
    format.Format.nAvgBytesPerSec = 48000 * 8;
    format.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    format.Samples.wValidBitsPerSample = 32;
    format.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    format.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

    constexpr REFERENCE_TIME kBufferDuration = 1000000; // 100 ms
    const DWORD streamFlags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                              AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                              AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    hr = audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, streamFlags,
                                 kBufferDuration, 0, &format.Format, nullptr);
    if (FAILED(hr)) {
        PublishStartup(false, "Windows audio device could not accept 48 kHz stereo float audio.");
        cleanup();
        return;
    }

    renderEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!renderEvent || FAILED(audioClient->SetEventHandle(renderEvent))) {
        PublishStartup(false, "Could not create the Windows audio render event.");
        cleanup();
        return;
    }

    UINT32 bufferFrames = 0;
    hr = audioClient->GetBufferSize(&bufferFrames);
    if (FAILED(hr) || bufferFrames == 0 ||
        FAILED(audioClient->GetService(IID_PPV_ARGS(&renderClient)))) {
        PublishStartup(false, "Could not initialize the Windows audio render buffer.");
        cleanup();
        return;
    }

    // Keep all WASAPI interfaces on this render thread. The worker receives
    // only immutable numeric clock snapshots, never a cross-thread COM pointer.
    if (SUCCEEDED(audioClient->GetService(IID_PPV_ARGS(&audioClock))) &&
        audioClock) {
        if (FAILED(audioClock->GetFrequency(&audioClockFrequency)) ||
            audioClockFrequency == 0) {
            SafeRelease(audioClock);
            audioClockFrequency = 0;
        }
    }
    if (!QueryPerformanceFrequency(&qpcFrequency) || qpcFrequency.QuadPart <= 0) {
        qpcFrequency.QuadPart = 0;
    }
    decode::AudioClockRateEstimator audioClockRateEstimator;
    uint64_t audioClockAnchorPosition = 0;
    bool audioClockAnchorSet = false;

    std::vector<float> samples;
    try {
        samples.resize(static_cast<std::size_t>(bufferFrames) * 2U);
    } catch (...) {
        PublishStartup(false, "Could not allocate the Windows audio render buffer.");
        cleanup();
        return;
    }

    int64_t firstQueuedAudioPts = (std::numeric_limits<int64_t>::min)();
    if (mediaAnchorSamples == (std::numeric_limits<int64_t>::min)() ||
        !queue.PeekNextPtsSamples(firstQueuedAudioPts) ||
        firstQueuedAudioPts == (std::numeric_limits<int64_t>::min)()) {
        PublishStartup(false, "The initial audio timestamp is unavailable or outside the shared presentation timeline.");
        cleanup();
        return;
    }

    // This cursor represents the media timestamp of the next frame submitted
    // to WASAPI. It advances for audio and silence alike, so a late producer
    // cannot cause already-rendered underrun time to be inserted a second time.
    int64_t nextRenderPtsSamples = mediaAnchorSamples;
    const auto fillRenderBuffer = [&](float* destination, std::size_t frames) {
        if (frames > static_cast<std::size_t>((std::numeric_limits<int64_t>::max)()) ||
            nextRenderPtsSamples > (std::numeric_limits<int64_t>::max)() -
                                       static_cast<int64_t>(frames)) {
            return false;
        }
        queue.ReadAligned(destination, frames, nextRenderPtsSamples);
        nextRenderPtsSamples += static_cast<int64_t>(frames);
        return true;
    };

    BYTE* initialDestination = nullptr;
    if (FAILED(renderClient->GetBuffer(bufferFrames, &initialDestination)) ||
        !initialDestination) {
        PublishStartup(false, "Could not prime the Windows audio render buffer.");
        cleanup();
        return;
    }
    if (!fillRenderBuffer(samples.data(), static_cast<std::size_t>(bufferFrames))) {
        renderClient->ReleaseBuffer(bufferFrames, AUDCLNT_BUFFERFLAGS_SILENT);
        PublishStartup(false, "The initial audio render timestamp exceeded the supported range.");
        cleanup();
        return;
    }
    std::memcpy(initialDestination, samples.data(), samples.size() * sizeof(float));
    if (FAILED(renderClient->ReleaseBuffer(bufferFrames, 0))) {
        PublishStartup(false, "Could not submit the initial Windows audio buffer.");
        cleanup();
        return;
    }

    // The render buffer is now prepared. Release Start() to the receiver
    // before the common A/V anchor so its first video frames can still meet
    // their deadlines while this thread waits to start the audio device.
    // active_ means prepared/scheduled here; cleanup clears it on any failure.
    active_.store(true);
    PublishStartup(true, {});

    // Prefill the WASAPI buffer before starting it at the receiver's common
    // monotonic anchor, so the first audible sample is not delayed by one
    // render-event period.
    const auto startDeadline = std::chrono::steady_clock::time_point(
        std::chrono::nanoseconds(startAtMonotonicNs));
    while (!stopRequested_.load() && std::chrono::steady_clock::now() < startDeadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (stopRequested_.load()) {
        cleanup();
        return;
    }

    // Capture the device-clock origin immediately before starting the
    // prefilled stream. IAudioClock positions may be nonzero, so media PTS
    // must be mapped relative to this position rather than absolute tick 0.
    if (audioClock && audioClockFrequency != 0) {
        UINT64 anchorPosition = 0;
        UINT64 anchorQpc100ns = 0;
        if (audioClock->GetPosition(&anchorPosition, &anchorQpc100ns) == S_OK &&
            anchorQpc100ns != 0) {
            audioClockAnchorPosition = anchorPosition;
            audioClockAnchorSet = true;
        }
    }

    hr = audioClient->Start();
    if (FAILED(hr)) {
        PublishRuntimeError("Windows audio device failed to start playback (HRESULT " +
                            std::to_string(static_cast<unsigned long>(hr)) + ").");
        cleanup();
        return;
    }
    clientStarted = true;

    const auto publishAudioClockSnapshot = [&]() noexcept {
        if (!audioClock || audioClockFrequency == 0 || qpcFrequency.QuadPart <= 0) return;
        UINT64 devicePosition = 0;
        UINT64 qpcPosition100ns = 0;
        const HRESULT clockResult =
            audioClock->GetPosition(&devicePosition, &qpcPosition100ns);
        // S_FALSE means the position sample was too slow to be considered
        // accurate. Keep the previous snapshot rather than publishing jitter.
        if (clockResult != S_OK || devicePosition == 0 ||
            qpcPosition100ns == 0) return;

        if (!audioClockAnchorSet) {
            // Some endpoints do not provide a usable clock position until
            // playback has started. In that case, establish the origin from
            // the first valid running-clock sample.
            audioClockAnchorPosition = devicePosition;
            audioClockAnchorSet = true;
        }
        audioClockRateEstimator.Observe(
            devicePosition, qpcPosition100ns, audioClockFrequency);
        decode::AudioClockSnapshot snapshot;
        snapshot.devicePosition = devicePosition;
        snapshot.deviceAnchorPosition = audioClockAnchorPosition;
        snapshot.qpcPosition100ns = qpcPosition100ns;
        snapshot.deviceFrequency = audioClockFrequency;
        snapshot.effectiveFrequency =
            audioClockRateEstimator.GetEffectiveFrequency(audioClockFrequency);
        snapshot.qpcFrequency = static_cast<uint64_t>(qpcFrequency.QuadPart);
        snapshot.mediaAnchorSamples = mediaAnchorSamples;
        snapshot.publishedSteadyNs =
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
        PublishAudioClock(snapshot);
    };
    publishAudioClockSnapshot();

    while (!stopRequested_.load()) {
        const DWORD waitResult = WaitForSingleObject(renderEvent, 100);
        if (stopRequested_.load()) break;
        if (waitResult == WAIT_TIMEOUT) continue;
        if (waitResult != WAIT_OBJECT_0) {
            PublishRuntimeError(waitResult == WAIT_FAILED
                ? "Waiting for the Windows audio render event failed (Win32 error " +
                      std::to_string(::GetLastError()) + ")."
                : "The Windows audio render event returned an unexpected wait status.");
            break;
        }

        publishAudioClockSnapshot();

        UINT32 paddingFrames = 0;
        hr = audioClient->GetCurrentPadding(&paddingFrames);
        if (FAILED(hr)) {
            PublishRuntimeError("Could not query Windows audio buffer padding (HRESULT " +
                                 std::to_string(static_cast<unsigned long>(hr)) + ").");
            break;
        }
        if (paddingFrames > bufferFrames) {
            PublishRuntimeError("Windows audio reported buffer padding larger than its render buffer.");
            break;
        }
        const UINT32 availableFrames = bufferFrames - paddingFrames;
        if (availableFrames == 0) continue;

        BYTE* destination = nullptr;
        hr = renderClient->GetBuffer(availableFrames, &destination);
        if (FAILED(hr) || !destination) {
            PublishRuntimeError("Could not acquire the Windows audio render buffer (HRESULT " +
                                 std::to_string(static_cast<unsigned long>(hr)) + ").");
            break;
        }

        const std::size_t totalSamples = static_cast<std::size_t>(availableFrames) * 2U;
        if (!fillRenderBuffer(samples.data(), static_cast<std::size_t>(availableFrames))) {
            renderClient->ReleaseBuffer(availableFrames, AUDCLNT_BUFFERFLAGS_SILENT);
            PublishRuntimeError("The audio render timestamp exceeded the supported range.");
            break;
        }
        std::memcpy(destination, samples.data(), totalSamples * sizeof(float));
        hr = renderClient->ReleaseBuffer(availableFrames, 0);
        if (FAILED(hr)) {
            PublishRuntimeError("Could not submit the Windows audio render buffer (HRESULT " +
                                 std::to_string(static_cast<unsigned long>(hr)) + ").");
            break;
        }
    }

    cleanup();
}

} // namespace playlink::output

#else

namespace playlink::output {

WasapiAudioOutput::~WasapiAudioOutput() {
    Stop();
}

bool WasapiAudioOutput::Start(decode::AudioPlaybackQueue&, int64_t, int64_t, std::string& outError) {
    outError = "WASAPI audio output is only available on Windows.";
    return false;
}

void WasapiAudioOutput::Stop() {
    stopRequested_.store(true);
    if (thread_.joinable()) thread_.join();
    active_.store(false);
    ClearAudioClock();
}

bool WasapiAudioOutput::GetRuntimeError(std::string& outError) const {
    outError.clear();
    return false;
}

bool WasapiAudioOutput::GetPresentationDeadline(int64_t, int64_t&) const {
    return false;
}

void WasapiAudioOutput::PublishAudioClock(const decode::AudioClockSnapshot&) {}

void WasapiAudioOutput::ClearAudioClock() {}

void WasapiAudioOutput::PublishRuntimeError(const std::string&) {}

void WasapiAudioOutput::PublishStartup(bool, const std::string&) {}

void WasapiAudioOutput::Run(decode::AudioPlaybackQueue&, int64_t, int64_t) noexcept {}

} // namespace playlink::output

#endif
