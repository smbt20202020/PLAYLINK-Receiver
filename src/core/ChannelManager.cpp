#include "core/ChannelManager.hpp"

namespace playlink::core {

ChannelManager::ChannelManager(AccessControl& accessControl)
: accessControl_(accessControl) {}

bool ChannelManager::AddChannel(const ChannelConfig& config, std::string& outError) {
outError.clear();
if (!accessControl_.IsAdminUnlocked()) {
    outError = "Administrator permissions are required to add channels.";
    return false;
}
if (config.id.empty()) {
    outError = "Channel ID cannot be empty.";
    return false;
}
if (FindChannel(config.id) != nullptr) {
    outError = "A channel with this ID already exists.";
    return false;
}

channels_.push_back(std::make_unique<ChannelProfile>(config));
return true;
}

bool ChannelManager::UpdateChannelConfig(const std::string& channelId, const ChannelConfig& newConfig, std::string& outError) {
outError.clear();
if (!accessControl_.IsAdminUnlocked()) {
    outError = "Administrator permissions are required to modify channel settings.";
    return false;
}

ChannelProfile* channel = FindChannel(channelId);
if (channel == nullptr) {
    outError = "Channel not found.";
    return false;
}

channel->UpdateConfig(newConfig);
return true;
}

bool ChannelManager::RemoveChannel(const std::string& channelId, std::string& outError) {
outError.clear();
if (!accessControl_.IsAdminUnlocked()) {
    outError = "Administrator permissions are required to remove channels.";
    return false;
}

for (auto it = channels_.begin(); it != channels_.end(); ++it) {
    if ((*it)->Config().id == channelId) {
        channels_.erase(it);
        return true;
    }
}

outError = "Channel not found.";
return false;
}

bool ChannelManager::StartChannel(const std::string& channelId, std::string& outError) {
outError.clear();
ChannelProfile* channel = FindChannel(channelId);
if (channel == nullptr) {
    outError = "Channel not found.";
    return false;
}

channel->SetRunState(ChannelRunState::Starting);
channel->SetRunState(ChannelRunState::Running);
return true;
}

bool ChannelManager::StopChannel(const std::string& channelId, std::string& outError) {
outError.clear();
ChannelProfile* channel = FindChannel(channelId);
if (channel == nullptr) {
    outError = "Channel not found.";
    return false;
}

channel->SetConnected(false);
channel->SetRunState(ChannelRunState::Stopped);
return true;
}

bool ChannelManager::SetChannelConnected(const std::string& channelId, bool connected) {
ChannelProfile* channel = FindChannel(channelId);
if (channel == nullptr) {
    return false;
}
channel->SetConnected(connected);
return true;
}

bool ChannelManager::SetChannelState(const std::string& channelId, ChannelRunState state) {
ChannelProfile* channel = FindChannel(channelId);
if (channel == nullptr) {
    return false;
}
channel->SetRunState(state);
return true;
}

std::vector<OperatorChannelView> ChannelManager::GetOperatorChannelViews() const {
std::vector<OperatorChannelView> views;
views.reserve(channels_.size());
for (const auto& channel : channels_) {
    views.push_back(channel->ToOperatorView());
}
return views;
}

std::size_t ChannelManager::ChannelCount() const {
return channels_.size();
}

ChannelProfile* ChannelManager::FindChannel(const std::string& channelId) {
for (const auto& channel : channels_) {
    if (channel->Config().id == channelId) {
        return channel.get();
    }
}
return nullptr;
}

const ChannelProfile* ChannelManager::FindChannel(const std::string& channelId) const {
for (const auto& channel : channels_) {
    if (channel->Config().id == channelId) {
        return channel.get();
    }
}
return nullptr;
}

} // namespace playlink::core
