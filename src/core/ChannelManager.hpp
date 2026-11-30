#pragma once

#include "core/AccessControl.hpp"
#include "core/ChannelProfile.hpp"

#include <memory>
#include <string>
#include <vector>

namespace playlink::core {

class ChannelManager {
public:
explicit ChannelManager(AccessControl& accessControl);

bool AddChannel(const ChannelConfig& config, std::string& outError);
bool UpdateChannelConfig(const std::string& channelId, const ChannelConfig& newConfig, std::string& outError);
bool RemoveChannel(const std::string& channelId, std::string& outError);

bool StartChannel(const std::string& channelId, std::string& outError);
bool StopChannel(const std::string& channelId, std::string& outError);
bool SetChannelConnected(const std::string& channelId, bool connected);
bool SetChannelState(const std::string& channelId, ChannelRunState state);

std::vector<OperatorChannelView> GetOperatorChannelViews() const;
std::size_t ChannelCount() const;

private:
ChannelProfile* FindChannel(const std::string& channelId);
const ChannelProfile* FindChannel(const std::string& channelId) const;

AccessControl& accessControl_;
std::vector<std::unique_ptr<ChannelProfile>> channels_;
};

} // namespace playlink::core
