#pragma once

#include "decode/FrameDecoder.hpp"
#include "ingest/SrtIngestTypes.hpp"

#include <string>

#include <atomic>
#include <functional>
#include <string>
#include <thread>

namespace playlink::app {

struct ReceiverOutputConfig {
    bool ndiEnabled = false;
    std::string ndiName = "PLAYLINK Receiver";
    bool sdiEnabled = false;
    std::string sdiDevice;
};

class ReceiverWorker {
public:
    using StatusCallback = std::function<void(const std::string&)>;
    using FrameCallback = std::function<void(const decode::DecodedFrame&)>;

    ReceiverWorker() = default;
    ~ReceiverWorker();
    ReceiverWorker(const ReceiverWorker&) = delete;
    ReceiverWorker& operator=(const ReceiverWorker&) = delete;

    bool Start(ingest::SrtIngestConfig config, ReceiverOutputConfig outputConfig,
               StatusCallback statusCallback, FrameCallback frameCallback,
               std::string& outError);
    void Stop();
    bool IsRunning() const { return running_.load(); }

private:
    void Run(ingest::SrtIngestConfig config, ReceiverOutputConfig outputConfig);

    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> running_{false};
    std::thread thread_;
    StatusCallback statusCallback_;
    FrameCallback frameCallback_;
};

} // namespace playlink::app
