#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "ingest/SrtIngestEngine.hpp"
#include "ingest/ReconnectBackoff.hpp"
#include "ingest/SrtConfigValidation.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

#if defined(PLAYLINK_HAS_SRT)
#include <srt/srt.h>
#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#endif
#endif

namespace playlink::ingest {

SrtIngestEngine::SrtIngestEngine(playlink::core::ChannelManager& channelManager)
    : channelManager_(channelManager) {
#if defined(PLAYLINK_HAS_SRT)
    if (srt_startup() == 0) {
        srtInitialized_ = true;
    }
#endif
    status_.nativeSrtEnabled = IsNativeSrtCompiled();
}

SrtIngestEngine::~SrtIngestEngine() {
    CloseNativeSocket();
#if defined(PLAYLINK_HAS_SRT)
    if (srtInitialized_) {
        srt_cleanup();
        srtInitialized_ = false;
    }
#endif
}

bool SrtIngestEngine::IsNativeSrtCompiled() {
#if defined(PLAYLINK_HAS_SRT)
    return true;
#else
    return false;
#endif
}

void SrtIngestEngine::SetEventCallback(IngestEventCallback callback) {
    callback_ = std::move(callback);
}

bool SrtIngestEngine::StartStream(const SrtIngestConfig& config, std::string& outError) {
    if (!ValidateSrtIngestConfig(config, outError)) {
        return false;
    }

#if !defined(PLAYLINK_HAS_SRT)
    outError = "Native libsrt support is not included in this build. No SRT connection was opened.";
    status_.channelId = config.channelId;
    status_.active = false;
    status_.connected = false;
    status_.nativeSrtEnabled = false;
    status_.lastMessage = outError;
    EmitEvent(IngestEventType::Failed, status_);
    return false;
#endif

    if (!channelManager_.StartChannel(config.channelId, outError)) {
        return false;
    }

    activeConfig_ = config;
    hasStream_ = true;

    status_.channelId = config.channelId;
    status_.active = true;
    status_.reconnectAttempt = 0;
    status_.nextRetryDelayMs = 0;
    status_.totalBytesReceived = 0;
    status_.nativeSrtEnabled = IsNativeSrtCompiled();

#if defined(PLAYLINK_HAS_SRT)
    if (!OpenNativeSocket(outError)) {
        CloseNativeSocket();
        hasStream_ = false;
        status_.active = false;
        status_.connected = false;
        status_.lastMessage = outError;
        channelManager_.SetChannelConnected(config.channelId, false);
        channelManager_.SetChannelState(config.channelId, playlink::core::ChannelRunState::Error);
        std::string stopError;
        channelManager_.StopChannel(config.channelId, stopError);
        EmitEvent(IngestEventType::Failed, status_);
        return false;
    }
#endif

    status_.connected = (config.role == playlink::core::TransportRole::Caller);
    status_.lastMessage = status_.connected ? "SRT caller connected" : "SRT listener waiting for caller";

    channelManager_.SetChannelConnected(config.channelId, status_.connected);
    if (status_.connected) {
        EmitEvent(IngestEventType::Connected, status_);
    } else {
        EmitEvent(IngestEventType::Starting, status_);
    }
    return true;
}

bool SrtIngestEngine::StopStream(const std::string& channelId, std::string& outError) {
    outError.clear();
    if (!hasStream_ || status_.channelId != channelId) {
        outError = "Active stream not found for channel.";
        return false;
    }

    CloseNativeSocket();

    if (!channelManager_.StopChannel(channelId, outError)) {
        return false;
    }

    status_.active = false;
    status_.connected = false;
    status_.reconnectAttempt = 0;
    status_.nextRetryDelayMs = 0;
    status_.lastMessage = "Stream stopped";
    hasStream_ = false;

    EmitEvent(IngestEventType::Stopped, status_);
    return true;
}

int SrtIngestEngine::PollPacket(const std::string& channelId, unsigned char* buffer, std::size_t capacity, std::string& outError) {
    outError.clear();
    if (!hasStream_ || status_.channelId != channelId) {
        outError = "Active stream not found for channel.";
        return -1;
    }
    if (buffer == nullptr || capacity == 0) {
        outError = "Receive buffer is empty.";
        return -1;
    }
    if (capacity > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        outError = "Receive buffer capacity exceeds the maximum supported SRT message size.";
        return -1;
    }

#if defined(PLAYLINK_HAS_SRT)
    if (socketHandle_ == SRT_INVALID_SOCK) {
        // A Caller socket can become invalid between StartStream and the first
        // demux read (for example, after an early transport teardown). Recover
        // the native socket here instead of terminating the worker with a
        // misleading "socket is not open" error.
        if (activeConfig_.role == playlink::core::TransportRole::Caller) {
            std::string reopenError;
            if (!OpenNativeSocket(reopenError)) {
                status_.connected = false;
                status_.lastMessage = reopenError.empty()
                    ? "SRT caller socket could not be reopened."
                    : reopenError;
                channelManager_.SetChannelConnected(channelId, false);
                EmitEvent(IngestEventType::Failed, status_);
                outError = status_.lastMessage;
                return -1;
            }
            status_.connected = true;
            status_.lastMessage = "SRT caller socket restored; receiving transport data.";
            channelManager_.SetChannelConnected(channelId, true);
            channelManager_.SetChannelState(channelId, playlink::core::ChannelRunState::Running);
            EmitEvent(IngestEventType::Connected, status_);
        } else if (listenerSocketHandle_ != SRT_INVALID_SOCK) {
            sockaddr clientAddr{};
            int addrLen = sizeof(clientAddr);
            const SRTSOCKET accepted = srt_accept(listenerSocketHandle_, &clientAddr, &addrLen);
            if (accepted == SRT_INVALID_SOCK) {
                const int acceptError = srt_getlasterror(nullptr);
                if (acceptError == SRT_EASYNCRCV || acceptError == SRT_ETIMEOUT) {
                    return 0;
                }
                outError = std::string("SRT accept error: ") + srt_getlasterror_str();
                const std::string reason = outError;
                HandleConnectionLost(channelId, reason, outError);
                return -1;
            }
            if (!activeConfig_.streamId.empty()) {
                char incomingStreamId[513]{};
                int streamIdLength = static_cast<int>(sizeof(incomingStreamId));
                if (srt_getsockopt(accepted, 0, SRTO_STREAMID,
                                   incomingStreamId, &streamIdLength) == SRT_ERROR) {
                    const std::string reason =
                        std::string("Could not read incoming SRT Stream ID: ") +
                        srt_getlasterror_str();
                    srt_close(accepted);
                    status_.lastMessage = reason;
                    EmitEvent(IngestEventType::Failed, status_);
                    return 0;
                }
                if (streamIdLength < 0 || streamIdLength > 512 ||
                    std::string(incomingStreamId,
                                static_cast<std::size_t>(streamIdLength)) != activeConfig_.streamId) {
                    srt_close(accepted);
                    status_.lastMessage = "Rejected SRT caller: Stream ID did not match.";
                    EmitEvent(IngestEventType::Failed, status_);
                    return 0;
                }
            }

            socketHandle_ = accepted;
            status_.connected = true;
            status_.lastMessage = "SRT client accepted";
            channelManager_.SetChannelConnected(channelId, true);
            channelManager_.SetChannelState(channelId, playlink::core::ChannelRunState::Running);
            EmitEvent(IngestEventType::Connected, status_);
        } else {
            outError = "SRT listener socket is not open; restart the listener to bind its port again.";
            status_.connected = false;
            status_.lastMessage = outError;
            EmitEvent(IngestEventType::Failed, status_);
            return -1;
        }
    }

    if (socketHandle_ == SRT_INVALID_SOCK) {
        outError = "SRT socket recovery did not produce a valid receive socket.";
        status_.connected = false;
        status_.lastMessage = outError;
        EmitEvent(IngestEventType::Failed, status_);
        return -1;
    }

    const int received = srt_recvmsg(socketHandle_,
                                     reinterpret_cast<char*>(buffer),
                                     static_cast<int>(capacity));
    if (received == SRT_ERROR) {
        const int lastErr = srt_getlasterror(nullptr);
        if (lastErr == SRT_EASYNCRCV || lastErr == SRT_ETIMEOUT) {
            return 0;
        }
        // Preserve the native receive failure before HandleConnectionLost()
        // closes the socket and potentially overwrites libsrt's thread-local error.
        int systemError = 0;
        const int srtErrorCode = srt_getlasterror(&systemError);
        const char* rawErrorText = srt_getlasterror_str();
        const std::string errorText =
            rawErrorText != nullptr && rawErrorText[0] != '\\0'
                ? rawErrorText
                : "libsrt did not provide an error description";
        const int socketState = static_cast<int>(srt_getsockstate(socketHandle_));
        outError = "SRT receive error: " + errorText +
                   " (libsrt error=" + std::to_string(srtErrorCode) +
                   ", system error=" + std::to_string(systemError) +
                   ", socket state=" + std::to_string(socketState) + ").";
        const std::string reason = outError;
        HandleConnectionLost(channelId, reason, outError);
        return -1;
    }
    if (received > 0) {
        status_.totalBytesReceived += static_cast<std::size_t>(received);
    }
    return received;
#else
    (void)buffer;
    (void)capacity;
    outError = "Native libsrt support is unavailable in this build.";
    return -1;
#endif
}

bool SrtIngestEngine::OpenNativeSocket(std::string& outError) {
#if defined(PLAYLINK_HAS_SRT)
    CloseNativeSocket();

    if (!srtInitialized_ && srt_startup() != 0) {
        outError = "Failed to initialize libsrt.";
        return false;
    }
    srtInitialized_ = true;

    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;

    const std::string bindHost = (activeConfig_.role == playlink::core::TransportRole::Listener && activeConfig_.host.empty())
                                   ? "0.0.0.0"
                                   : activeConfig_.host;
    const std::string portStr = std::to_string(activeConfig_.port);

    addrinfo* res = nullptr;
    if (getaddrinfo(bindHost.c_str(), portStr.c_str(), &hints, &res) != 0 || res == nullptr) {
        outError = "Failed to resolve SRT address.";
        return false;
    }

    const SRTSOCKET sock = srt_create_socket();
    if (sock == SRT_INVALID_SOCK) {
        freeaddrinfo(res);
        outError = std::string("srt_create_socket failed: ") + srt_getlasterror_str();
        return false;
    }

    const int latency = activeConfig_.latencyMs;
    const int rcvTimeout = activeConfig_.recvTimeoutMs;
    if (srt_setsockopt(sock, 0, SRTO_RCVLATENCY, &latency, sizeof(latency)) == SRT_ERROR ||
        srt_setsockopt(sock, 0, SRTO_PEERLATENCY, &latency, sizeof(latency)) == SRT_ERROR ||
        srt_setsockopt(sock, 0, SRTO_RCVTIMEO, &rcvTimeout, sizeof(rcvTimeout)) == SRT_ERROR) {
        outError = std::string("Could not configure SRT latency or receive timeout: ") +
                   srt_getlasterror_str();
        srt_close(sock);
        freeaddrinfo(res);
        return false;
    }

    // SRTO_RCVSYN also controls whether srt_connect/srt_accept is
    // synchronous. Caller mode must keep it enabled until the handshake
    // completes; otherwise srt_connect returns while the socket is still
    // SRTS_CONNECTING and the first receive fails with SRT_ENOCONN.
    // Listener mode needs non-blocking accept so the worker can poll safely.
    const bool receiveSync = (activeConfig_.role == playlink::core::TransportRole::Caller);
    if (srt_setsockopt(sock, 0, SRTO_RCVSYN, &receiveSync, sizeof(receiveSync)) == SRT_ERROR) {
        outError = std::string("Could not configure SRT connection/receive mode: ") + srt_getlasterror_str();
        srt_close(sock);
        freeaddrinfo(res);
        return false;
    }

    if (activeConfig_.passphrase.empty()) {
        // This receiver is frequently used with unencrypted SRT relays.
        // Explicitly disable keying/encryption instead of relying on the
        // linked libsrt build's defaults or a stale UI key-length value.
        const int keyLen = 0;
        const bool enforceEncryption = false;
        if (srt_setsockopt(sock, 0, SRTO_PBKEYLEN, &keyLen, sizeof(keyLen)) == SRT_ERROR ||
            srt_setsockopt(sock, 0, SRTO_ENFORCEDENCRYPTION,
                           &enforceEncryption, sizeof(enforceEncryption)) == SRT_ERROR) {
            outError = std::string("Could not disable SRT encryption: ") + srt_getlasterror_str();
            srt_close(sock);
            freeaddrinfo(res);
            return false;
        }
    } else {
        const int keyLen = activeConfig_.pbKeyLen;
        if (srt_setsockopt(sock, 0, SRTO_PBKEYLEN, &keyLen, sizeof(keyLen)) == SRT_ERROR ||
            srt_setsockopt(sock, 0, SRTO_PASSPHRASE,
                           activeConfig_.passphrase.c_str(),
                           static_cast<int>(activeConfig_.passphrase.size())) == SRT_ERROR) {
            outError = std::string("Could not configure SRT encryption: ") + srt_getlasterror_str();
            srt_close(sock);
            freeaddrinfo(res);
            return false;
        }
    }

    // Stream ID is sent by the Caller. In Listener mode the configured
    // value is an expected ID and is checked on the socket returned by accept.
    if (activeConfig_.role == playlink::core::TransportRole::Caller &&
        !activeConfig_.streamId.empty() &&
        srt_setsockopt(sock, 0, SRTO_STREAMID, activeConfig_.streamId.c_str(),
                       static_cast<int>(activeConfig_.streamId.size())) == SRT_ERROR) {
        outError = std::string("Could not configure SRT Stream ID: ") + srt_getlasterror_str();
        srt_close(sock);
        freeaddrinfo(res);
        return false;
    }

    int statusCode = SRT_ERROR;
    if (activeConfig_.role == playlink::core::TransportRole::Listener) {
        statusCode = srt_bind(sock, res->ai_addr, static_cast<int>(res->ai_addrlen));
        if (statusCode != SRT_ERROR) {
            statusCode = srt_listen(sock, 1);
        }
        freeaddrinfo(res);
        if (statusCode == SRT_ERROR) {
            outError = std::string("SRT listen failed: ") + srt_getlasterror_str();
            srt_close(sock);
            return false;
        }
        listenerSocketHandle_ = sock;
        socketHandle_ = -1;
        return true;
    }

    const int connectTimeout = activeConfig_.connectTimeoutMs;
    if (srt_setsockopt(sock, 0, SRTO_CONNTIMEO,
                       &connectTimeout, sizeof(connectTimeout)) == SRT_ERROR) {
        outError = std::string("Could not configure SRT connection timeout: ") +
                   srt_getlasterror_str();
        srt_close(sock);
        freeaddrinfo(res);
        return false;
    }

    statusCode = srt_connect(sock, res->ai_addr, static_cast<int>(res->ai_addrlen));
    freeaddrinfo(res);

    if (statusCode == SRT_ERROR) {
        // Capture libsrt's thread-local error before making any further SRT
        // calls; otherwise cleanup/state queries can overwrite the cause.
        int systemError = 0;
        const int srtErrorCode = srt_getlasterror(&systemError);
        const char* rawErrorText = srt_getlasterror_str();
        const std::string errorText =
            rawErrorText != nullptr && rawErrorText[0] != '\\0'
                ? rawErrorText
                : "libsrt did not provide an error description";
        const int socketState = static_cast<int>(srt_getsockstate(sock));

        outError = "SRT connection failed: " + errorText +
                   " (libsrt error=" + std::to_string(srtErrorCode) +
                   ", system error=" + std::to_string(systemError) +
                   ", socket state=" + std::to_string(socketState) +
                   ", endpoint=" + activeConfig_.host + ":" +
                   std::to_string(activeConfig_.port) + ").";
        srt_close(sock);
        return false;
    }

    // The Caller handshake has completed with SRTO_RCVSYN enabled.
    // Switch only the receive operation to non-blocking after connect so
    // PollPacket can safely return to the demuxer when no packet is ready.
    const bool nonBlockingReceive = false;
    if (srt_setsockopt(sock, 0, SRTO_RCVSYN,
                       &nonBlockingReceive, sizeof(nonBlockingReceive)) == SRT_ERROR) {
        outError = std::string("SRT connected, but non-blocking receive setup failed: ") +
                   srt_getlasterror_str();
        srt_close(sock);
        return false;
    }

    socketHandle_ = sock;
    return true;
#else
    outError = "Native libsrt support is unavailable in this build.";
    return false;
#endif
}

void SrtIngestEngine::CloseNativeSocket() {
#if defined(PLAYLINK_HAS_SRT)
    if (socketHandle_ != SRT_INVALID_SOCK) {
        srt_close(socketHandle_);
        socketHandle_ = SRT_INVALID_SOCK;
    }
    if (listenerSocketHandle_ != SRT_INVALID_SOCK) {
        srt_close(listenerSocketHandle_);
        listenerSocketHandle_ = SRT_INVALID_SOCK;
    }
#else
    socketHandle_ = -1;
    listenerSocketHandle_ = -1;
#endif
}

bool SrtIngestEngine::HandleConnectionLost(const std::string& channelId,
                                           const std::string& reason,
                                           std::string& outError) {
    if (!hasStream_ || status_.channelId != channelId) {
        outError = "Stream is not running for this channel.";
        return false;
    }

    CloseNativeSocket();
    status_.connected = false;
    channelManager_.SetChannelConnected(channelId, false);
    channelManager_.SetChannelState(channelId, playlink::core::ChannelRunState::Reconnecting);
    EmitEvent(IngestEventType::Disconnected, status_);

    if (!activeConfig_.reconnect.enabled) {
        status_.active = false;
        status_.lastMessage = reason.empty() ? "Connection lost" : reason;
        channelManager_.SetChannelState(channelId, playlink::core::ChannelRunState::Error);
        EmitEvent(IngestEventType::Failed, status_);
        return true;
    }

    if (activeConfig_.reconnect.maxAttempts > 0 &&
        status_.reconnectAttempt >= activeConfig_.reconnect.maxAttempts) {
        status_.active = false;
        status_.lastMessage = "Max reconnect attempts reached";
        channelManager_.SetChannelState(channelId, playlink::core::ChannelRunState::Error);
        EmitEvent(IngestEventType::Failed, status_);
        return true;
    }

    status_.reconnectAttempt += 1;
    status_.nextRetryDelayMs = ComputeNextDelayMs(status_.reconnectAttempt);
    status_.lastMessage = reason.empty() ? "Reconnecting..." : reason;
    EmitEvent(IngestEventType::ReconnectScheduled, status_);
    return true;
}

bool SrtIngestEngine::AdvanceReconnect(const std::string& channelId, bool simulateSuccess, std::string& outError) {
    outError.clear();
    if (!hasStream_ || status_.channelId != channelId) {
        outError = "Stream not found for reconnect advance.";
        return false;
    }

    EmitEvent(IngestEventType::ReconnectAttempt, status_);

#if defined(PLAYLINK_HAS_SRT)
    (void)simulateSuccess;
    std::string openErr;
    if (OpenNativeSocket(openErr)) {
        status_.connected = (activeConfig_.role == playlink::core::TransportRole::Caller);
        status_.reconnectAttempt = 0;
        status_.nextRetryDelayMs = 0;
        status_.lastMessage = "SRT reconnected";
        channelManager_.SetChannelConnected(channelId, status_.connected);
        channelManager_.SetChannelState(channelId, status_.connected ? playlink::core::ChannelRunState::Running : playlink::core::ChannelRunState::Starting);
        EmitEvent(status_.connected ? IngestEventType::Connected : IngestEventType::Starting, status_);
        return true;
    }
    return HandleConnectionLost(channelId, openErr, outError);
#else
    (void)simulateSuccess;
    return HandleConnectionLost(channelId, "Native libsrt support is unavailable in this build.", outError);
#endif
}

bool SrtIngestEngine::GetStatus(const std::string& channelId, IngestStatus& outStatus) const {
    if (!hasStream_ || status_.channelId != channelId) {
        return false;
    }
    outStatus = status_;
    return true;
}

int SrtIngestEngine::ComputeNextDelayMs(int attemptNumber) const {
    return ComputeReconnectDelayMs(activeConfig_.reconnect.baseDelayMs,
                                   activeConfig_.reconnect.maxDelayMs,
                                   attemptNumber);
}

void SrtIngestEngine::EmitEvent(IngestEventType type, const IngestStatus& status) {
    if (callback_) {
        callback_(type, status);
    }
}

} // namespace playlink::ingest
