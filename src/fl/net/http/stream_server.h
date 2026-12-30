#pragma once

#ifdef FASTLED_HAS_NETWORKING

#include "fl/net/http/stream_transport.h"
#include "fl/stl/asio/http/native_server.h"  // IWYU pragma: keep
#include "fl/net/http/chunked_encoding.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/string.h"
#include "fl/stl/unique_ptr.h"
#include "fl/stl/flat_map.h"
#include "fl/stl/vector.h"
#include "fl/stl/noexcept.h"

namespace fl {
namespace net {
namespace http {

/// HTTP streaming server for RPC
/// Extends HttpStreamTransport with server-side HTTP logic
/// Accepts HTTP POST requests and sends JSON-RPC responses
/// Supports multiple concurrent clients with chunked encoding
class HttpStreamServer : public HttpStreamTransport {
public:
    /// Constructor
    /// @param port Server port (default: 8080)
    /// @param heartbeatIntervalMs Heartbeat interval in milliseconds (default: 30000ms = 30s)
    HttpStreamServer(u16 port = 8080, u32 heartbeatIntervalMs = 30000) FL_NO_EXCEPT;

    /// Virtual destructor
    ~HttpStreamServer() FL_NO_EXCEPT override;

    // Connection Management (override from HttpStreamTransport)

    /// Start HTTP server (listen for connections)
    /// @return true if server started successfully, false otherwise
    bool connect() FL_NO_EXCEPT override;

    /// Stop HTTP server (disconnect all clients)
    void disconnect() FL_NO_EXCEPT override;

    /// Check if server is listening
    /// @return true if listening, false otherwise
    bool isConnected() const FL_NO_EXCEPT override;

    // Server-specific methods

    /// Get actual listening port (useful when constructed with port 0)
    /// @return Actual port number
    u16 port() const FL_NO_EXCEPT;

    /// Accept new client connections (non-blocking)
    /// Call this in update loop to accept new clients
    void acceptClients() FL_NO_EXCEPT;

    /// Get number of connected clients
    /// @return Number of connected clients
    size_t getClientCount() const FL_NO_EXCEPT;

    /// Disconnect specific client
    /// @param clientId Client ID
    void disconnectClient(u32 clientId) FL_NO_EXCEPT;

    /// Get list of connected client IDs
    /// @return Vector of client IDs
    fl::vector<u32> getClientIds() const FL_NO_EXCEPT;

protected:
    // Abstract methods implementation (from HttpStreamTransport)

    /// Send raw data to all connected clients (broadcast)
    /// @param data Data to send
    /// @return Number of bytes sent, or -1 on error
    int sendData(fl::span<const u8> data) FL_NO_EXCEPT override;

    /// Receive raw data from any client
    /// Processes data from all clients, returns first available
    /// @param buffer Buffer to receive data into
    /// @return Number of bytes received, or -1 on error
    int recvData(fl::span<u8> buffer) FL_NO_EXCEPT override;

    void consumeReceived(fl::span<const u8> data) FL_NO_EXCEPT override;

    /// Trigger reconnection (for server: disconnect all and restart)
    void triggerReconnect() FL_NO_EXCEPT override;

private:
    /// Client connection state
    struct ClientState {
        u32 clientId;
        bool httpHeaderReceived;
        bool httpHeaderSent;
        fl::shared_ptr<ChunkedReader> reader;
        fl::vector<u8> pendingData;  // Data waiting to be processed
        fl::string headerBuffer;     // Accumulates partial HTTP header reads

        // Default constructor (required for map operations)
        ClientState() FL_NO_EXCEPT
            : clientId(0)
            , httpHeaderReceived(false)
            , httpHeaderSent(false)
            , pendingData()
        {
        }

        ClientState(u32 id)
            FL_NO_EXCEPT : clientId(id)
            , httpHeaderReceived(false)
            , httpHeaderSent(false)
            , pendingData()
        {
        }
    };

    /// Read and validate HTTP request header from client
    /// @param clientId Client ID
    /// @return true if valid request header received, false otherwise
    bool readHttpRequestHeader(u32 clientId) FL_NO_EXCEPT;

    /// Send HTTP response header to client
    /// @param clientId Client ID
    /// @return true if sent successfully, false otherwise
    bool sendHttpResponseHeader(u32 clientId) FL_NO_EXCEPT;

    /// Process incoming data from client
    /// @param clientId Client ID
    /// @return true if data processed successfully, false otherwise
    bool processClientData(u32 clientId) FL_NO_EXCEPT;

    /// Get or create client state
    /// @param clientId Client ID
    /// @return Pointer to client state, or nullptr on error
    ClientState* getOrCreateClientState(u32 clientId) FL_NO_EXCEPT;

    /// Remove client state
    /// @param clientId Client ID
    void removeClientState(u32 clientId) FL_NO_EXCEPT;

    /// Native socket server
    fl::unique_ptr<NativeHttpServer> mNativeServer;

    /// Server port
    u16 mPort;

    /// Client states (maps client ID to state)
    fl::flat_map<u32, ClientState> mClientStates;

    /// Buffer for reading data from clients
    fl::vector<u8> mRecvBuffer;

    /// Last client ID that sent data (for round-robin processing)
    u32 mLastProcessedClientId;
};

}  // namespace http
}  // namespace net
}  // namespace fl

#endif // FASTLED_HAS_NETWORKING
