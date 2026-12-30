#pragma once

#ifdef FASTLED_HAS_NETWORKING

#include "fl/net/http/stream_server.h"
#include "fl/stl/string.h"
#include "fl/stl/stdint.h"
#include "fl/log/log.h"
#include "fl/stl/noexcept.h"
namespace fl {
namespace net {
namespace http {

HttpStreamServer::HttpStreamServer(u16 port, u32 heartbeatIntervalMs)
    FL_NO_EXCEPT : HttpStreamTransport("0.0.0.0", port, heartbeatIntervalMs)
    , mPort(port)
    , mLastProcessedClientId(0) {
    // Create native server with default connection config
    ConnectionConfig config;
    mNativeServer = fl::make_unique<NativeHttpServer>(mPort, config);

    // Pre-allocate receive buffer (16KB should be enough for most requests)
    mRecvBuffer.reserve(16384);
}

HttpStreamServer::~HttpStreamServer() FL_NO_EXCEPT {
    disconnect();
}

bool HttpStreamServer::connect() FL_NO_EXCEPT {
    // If already listening, return true
    if (isConnected()) {
        return true;
    }

    // Start listening
    if (!mNativeServer->start()) {
        return false;
    }

    // Mark connection as established in base class
    mConnection.onConnected();

    return true;
}

void HttpStreamServer::disconnect() FL_NO_EXCEPT {
    if (mNativeServer) {
        mNativeServer->stop();
    }
    mClientStates.clear();
    mConnection.onDisconnected();
}

bool HttpStreamServer::isConnected() const FL_NO_EXCEPT {
    return mNativeServer && mNativeServer->isListening();
}

u16 HttpStreamServer::port() const FL_NO_EXCEPT {
    return mNativeServer ? mNativeServer->port() : 0;
}

void HttpStreamServer::acceptClients() FL_NO_EXCEPT {
    if (!isConnected()) {
        return;
    }

    // Accept new clients (non-blocking)
    mNativeServer->acceptClients();

    // Get list of all client IDs
    fl::vector<u32> clientIds = mNativeServer->getClientIds();

    // Process each client's HTTP header if not already done
    for (u32 clientId : clientIds) {
        ClientState* state = getOrCreateClientState(clientId);
        if (!state) {
            continue;
        }

        if (state->httpHeaderReceived) continue;
        const HeaderResult result = readHttpRequestHeader(*state);
        if (result == HeaderResult::Pending) continue;
        if (result == HeaderResult::Rejected || !sendHttpResponseHeader(clientId)) {
            disconnectClient(clientId);
        }
    }

    // Clean up disconnected clients
    fl::vector<u32> activeClientIds = mNativeServer->getClientIds();
    fl::vector<u32> toRemove;

    for (auto& pair : mClientStates) {
        u32 clientId = pair.first;
        bool found = false;
        for (u32 activeId : activeClientIds) {
            if (activeId == clientId) {
                found = true;
                break;
            }
        }
        if (!found) {
            toRemove.push_back(clientId);
        }
    }

    for (u32 clientId : toRemove) {
        removeClientState(clientId);
    }
}

size_t HttpStreamServer::getClientCount() const FL_NO_EXCEPT {
    return mNativeServer ? mNativeServer->getClientCount() : 0;
}

void HttpStreamServer::disconnectClient(u32 clientId) FL_NO_EXCEPT {
    if (mNativeServer) {
        mNativeServer->disconnectClient(clientId);
    }
    removeClientState(clientId);
}

fl::vector<u32> HttpStreamServer::getClientIds() const FL_NO_EXCEPT {
    return mNativeServer ? mNativeServer->getClientIds() : fl::vector<u32>();
}

int HttpStreamServer::sendData(fl::span<const u8> data) FL_NO_EXCEPT {
    if (!isConnected()) {
        return -1;
    }

    // Broadcast to all clients
    mNativeServer->broadcast(data);
    return static_cast<int>(data.size());
}

int HttpStreamServer::recvData(fl::span<u8> buffer) FL_NO_EXCEPT {
    if (!isConnected()) {
        return -1;
    }

    // Get list of all client IDs
    fl::vector<u32> clientIds = mNativeServer->getClientIds();
    if (clientIds.empty()) {
        return 0;  // No clients connected
    }

    // Round-robin through clients to avoid starvation
    // Start from the last processed client + 1
    size_t startIdx = 0;
    for (size_t i = 0; i < clientIds.size(); i++) {
        if (clientIds[i] == mLastProcessedClientId) {
            startIdx = (i + 1) % clientIds.size();
            break;
        }
    }

    // Try each client starting from startIdx
    for (size_t offset = 0; offset < clientIds.size(); offset++) {
        size_t idx = (startIdx + offset) % clientIds.size();
        u32 clientId = clientIds[idx];

        ClientState* state = getOrCreateClientState(clientId);
        if (!state || !state->httpHeaderReceived || !state->httpHeaderSent) {
            continue;  // Skip clients that haven't completed HTTP handshake
        }

        // A single read may have included body bytes after the handshake.
        if (!state->pendingData.empty()) {
            const size_t count = state->pendingData.size() < buffer.size()
                ? state->pendingData.size() : buffer.size();
            for (size_t i = 0; i < count; ++i) {
                buffer[i] = state->pendingData[i];
            }
            state->pendingData.erase_range(state->pendingData.begin(), count);
            mLastProcessedClientId = clientId;
            return static_cast<u16>(count);  // At most one 256-byte header read.
        }

        // Try to receive data from this client
        int received = mNativeServer->recv(clientId, buffer);
        if (received > 0) {
            mLastProcessedClientId = clientId;
            return received;
        }
    }

    return 0;  // No data available from any client
}

void HttpStreamServer::consumeReceived(fl::span<const u8> data) FL_NO_EXCEPT {
    const u32 clientId = mLastProcessedClientId;
    auto it = mClientStates.find(clientId);
    if (it == mClientStates.end()) {
        return;
    }
    if (!it->second.reader) {
        it->second.reader = fl::make_shared<ChunkedReader>();
    }
    // A reply callback can remove a client or move the map's storage.
    auto reader = it->second.reader;
    if (!reader) {
        disconnectClient(clientId);
        return;
    }
    reader->feed(data);
    if (parseChunkedMessages(*reader)) {
        disconnectClient(clientId);
    }
}

void HttpStreamServer::triggerReconnect() FL_NO_EXCEPT {
    // For server: disconnect all clients and restart
    disconnect();
    connect();
}

HttpStreamServer::HeaderResult
HttpStreamServer::readHttpRequestHeader(ClientState& state) FL_NO_EXCEPT {
    constexpr size_t maxHeaderSize = 8192;
    u8 buffer[256];
    fl::string& hdr = state.headerBuffer;
    while (hdr.size() < maxHeaderSize) {
        const size_t remaining = maxHeaderSize - hdr.size();
        const size_t limit = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
        const int received = mNativeServer->recv(state.clientId, {buffer, limit});
        if (received < 0) return HeaderResult::Rejected;
        if (received == 0) return HeaderResult::Pending;

        const size_t count = static_cast<size_t>(received);
        const size_t previous = hdr.size();
        hdr.append(reinterpret_cast<const char*>(buffer), count); // ok reinterpret cast
        if (hdr.size() != previous + count) return HeaderResult::Rejected;

        const size_t pos = hdr.find("\r\n\r\n");
        if (pos == fl::string::npos) continue;

        // Only header bytes may satisfy the handshake. The delimiter ended
        // in this read, so any body bytes fit in the current buffer.
        const size_t extra = hdr.size() - (pos + 4);
        hdr.resize(pos + 4);
        if (hdr.find("POST /rpc ") != 0 ||
            (hdr.find("Content-Type: application/json") == fl::string::npos &&
             hdr.find("content-type: application/json") == fl::string::npos) ||
            (hdr.find("Transfer-Encoding: chunked") == fl::string::npos &&
             hdr.find("transfer-encoding: chunked") == fl::string::npos)) {
            return HeaderResult::Rejected;
        }

        if (extra != 0) {
            if (extra > count) return HeaderResult::Rejected;
            state.pendingData.insert(state.pendingData.end(),
                                     buffer + count - extra, buffer + count);
            if (state.pendingData.size() != extra) return HeaderResult::Rejected;
        }
        state.httpHeaderReceived = true;
        return HeaderResult::Accepted;
    }
    return HeaderResult::Rejected;
}

bool HttpStreamServer::sendHttpResponseHeader(u32 clientId) FL_NO_EXCEPT {
    ClientState* state = getOrCreateClientState(clientId);
    if (!state) {
        return false;
    }

    if (state->httpHeaderSent) {
        return true;  // Already sent
    }

    // Build HTTP 200 OK response header
    fl::string header;
    header.append("HTTP/1.1 200 OK\r\n");
    header.append("Content-Type: application/json\r\n");
    header.append("Transfer-Encoding: chunked\r\n");
    header.append("Connection: keep-alive\r\n");
    header.append("\r\n");

    // Send header
    int sent = mNativeServer->send(clientId, fl::span<const u8>(reinterpret_cast<const u8*>(header.c_str()), header.size())); // ok reinterpret cast
    if (sent != static_cast<int>(header.size())) {
        return false;
    }

    state->httpHeaderSent = true;
    return true;
}

HttpStreamServer::ClientState* HttpStreamServer::getOrCreateClientState(u32 clientId) FL_NO_EXCEPT {
    // Check if state already exists
    auto it = mClientStates.find(clientId);
    if (it != mClientStates.end()) {
        return &it->second;
    }

    // Create new state
    if (!mClientStates.try_set(clientId, ClientState(clientId))) return nullptr;

    // Find and return the newly created state
    it = mClientStates.find(clientId);
    if (it != mClientStates.end()) {
        return &it->second;
    }

    return nullptr;
}

void HttpStreamServer::removeClientState(u32 clientId) FL_NO_EXCEPT {
    auto it = mClientStates.find(clientId);
    if (it != mClientStates.end()) {
        mClientStates.erase(it);
    }
}

}  // namespace http
}  // namespace net
}  // namespace fl

#endif // FASTLED_HAS_NETWORKING
