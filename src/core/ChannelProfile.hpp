#pragma once

#include <string>

namespace playlink::core {

enum class TransportRole {
    Caller,
    Listener
};

enum class ChannelRunState {
    Stopped,
    Starting,
    Running,
    Reconnecting,
    Error
};

struct OperatorChannelView {
    std::string id;
    std::string displayName;
    ChannelRunState runState = ChannelRunState::Stopped;
    bool connected = false;
    bool audioMuted = false;
    int audioVolumePercent = 100;
    std::string activeOutputSummary;
};

struct ChannelConfig {
    std::string id;
    std::string displayName;
    bool enabled = false;

    TransportRole transportRole = TransportRole::Caller;
    std::string endpointAddress;
    int endpointPort = 0;
    std::string connectionSecret;

    bool audioMuted = false;
    int audioVolumePercent = 100;
    std::string selectedOutputType = "GPU Display";
};

class ChannelProfile {
public:
    explicit ChannelProfile(ChannelConfig config);

    const ChannelConfig& Config() const;
    void UpdateConfig(const ChannelConfig& newConfig);

    ChannelRunState RunState() const;
    void SetRunState(ChannelRunState state);

    bool IsConnected() const;
    void SetConnected(bool connected);

    void SetAudioMuted(bool muted);
    void SetAudioVolume(int volumePercent);

    OperatorChannelView ToOperatorView() const;

private:
    ChannelConfig config_;
    ChannelRunState runState_ = ChannelRunState::Stopped;
    bool connected_ = false;
};

} // namespace playlink::core
