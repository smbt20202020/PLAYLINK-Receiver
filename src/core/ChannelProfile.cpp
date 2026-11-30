#include "core/ChannelProfile.hpp"

#include <algorithm>

namespace playlink::core {

ChannelProfile::ChannelProfile(ChannelConfig config)
    : config_(std::move(config)) {
    config_.audioVolumePercent = std::clamp(config_.audioVolumePercent, 0, 100);
}

const ChannelConfig& ChannelProfile::Config() const {
    return config_;
}

void ChannelProfile::UpdateConfig(const ChannelConfig& newConfig) {
    config_ = newConfig;
    config_.audioVolumePercent = std::clamp(config_.audioVolumePercent, 0, 100);
}

ChannelRunState ChannelProfile::RunState() const {
    return runState_;
}

void ChannelProfile::SetRunState(ChannelRunState state) {
    runState_ = state;
}

bool ChannelProfile::IsConnected() const {
    return connected_;
}

void ChannelProfile::SetConnected(bool connected) {
    connected_ = connected;
}

void ChannelProfile::SetAudioMuted(bool muted) {
    config_.audioMuted = muted;
}

void ChannelProfile::SetAudioVolume(int volumePercent) {
    config_.audioVolumePercent = std::clamp(volumePercent, 0, 100);
}

OperatorChannelView ChannelProfile::ToOperatorView() const {
    OperatorChannelView view;
    view.id = config_.id;
    view.displayName = config_.displayName.empty() ? "Unnamed Feed" : config_.displayName;
    view.runState = runState_;
    view.connected = connected_;
    view.audioMuted = config_.audioMuted;
    view.audioVolumePercent = config_.audioVolumePercent;
    view.activeOutputSummary = config_.selectedOutputType;
    return view;
}

} // namespace playlink::core
