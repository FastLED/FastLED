/// @file net/http/server.cpp.hpp
/// @brief HTTP server implementation

#pragma once

#include "fl/stl/asio/http/server.h"
#include "fl/stl/stdio.h"  // fl::snprintf — avoids _svfprintf_r (#2773 item 1.1)
#include "fl/stl/atomic.h"
#include "fl/task/executor.h"
#include "platforms/esp/is_esp.h"  // ok platform headers - for FL_IS_ESP32  // IWYU pragma: keep

// Common includes needed by both POSIX/Windows and ESP32 implementations
#include "fl/stl/cctype.h"
#include "fl/stl/cstring.h"
#include "fl/stl/limits.h"
#include "fl/stl/malloc.h"
#include "fl/log/log.h"

// ESP32 HTTP server header (must be before namespace declarations)
// Requires IDF 4.0+ for HTTPD_500_INTERNAL_SERVER_ERROR, httpd_resp_send_err, etc.
#include "platforms/esp/esp_version.h"  // ok platform headers  // IWYU pragma: keep
#if defined(FL_IS_ESP32) && !defined(FASTLED_HAS_NETWORKING) && ESP_IDF_VERSION_4_OR_HIGHER
#include "fl/stl/singleton.h"  // for Singleton
// IWYU pragma: begin_keep
#include <esp_http_server.h>
// IWYU pragma: end_keep
#endif

#ifdef FASTLED_HAS_NETWORKING

#include "platforms/time_platform.h"

// Platform-specific socket includes
#ifdef FL_IS_WIN
    #include "platforms/win/socket_win.h"  // ok platform headers  // IWYU pragma: keep
    #define SOCKET_ERROR_WOULD_BLOCK WSAEWOULDBLOCK
    #define SOCKET_ERROR_IN_PROGRESS WSAEINPROGRESS
#else
    #include "platforms/posix/socket_posix.h"  // ok platform headers (includes all system socket headers)  // IWYU pragma: keep
#include "fl/stl/noexcept.h"
    #define SOCKET_ERROR_WOULD_BLOCK EWOULDBLOCK
    #define SOCKET_ERROR_IN_PROGRESS EINPROGRESS
#endif

namespace fl {
namespace asio {
namespace http {

// ========== Async System Integration ==========

/// Internal async runner helper for Server
/// This bridges the Server::update() method (which returns size_t)
/// with the runner interface (which requires void update())
class Server::ServerAsyncRunner : public task::Runner {
public:
    explicit ServerAsyncRunner(Server* server) FL_NO_EXCEPT : mServer(server) {}

    void update() FL_NO_EXCEPT override {
        if (mServer) {
            mServer->update();  // Call server's update() and discard return value
        }
    }

    bool has_active_tasks() const FL_NO_EXCEPT override {
        return mServer && mServer->is_running();
    }

    size_t active_task_count() const FL_NO_EXCEPT override {
        return (mServer && mServer->is_running()) ? mServer->mClientSockets.size() : 0;
    }

private:
    Server* mServer;
};

namespace {

// Connection timeout (30 seconds)
constexpr u32 CONNECTION_TIMEOUT_MS = 30000;

// Helper: Case-insensitive string comparison
bool iequals(const string& a, const string& b) FL_NO_EXCEPT {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (fl::tolower(a[i]) != fl::tolower(b[i])) return false;
    }
    return true;
}

// Helper: Trim whitespace from string
string trim(const string& s) FL_NO_EXCEPT {
    size_t start = 0;
    while (start < s.size() && fl::isspace(s[start])) ++start;
    size_t end = s.size();
    while (end > start && fl::isspace(s[end - 1])) --end;
    return s.substr(start, end - start);
}

// Helper: Split string by delimiter
vector<string> split(const string& s, char delimiter) FL_NO_EXCEPT {
    vector<string> tokens;
    size_t start = 0;
    size_t end = s.find(delimiter);
    while (end != string::npos) {
        tokens.push_back(s.substr(start, end - start));
        start = end + 1;
        end = s.find(delimiter, start);
    }
    tokens.push_back(s.substr(start));
    return tokens;
}

// Helper: Parse query string (e.g., "?id=123&name=test")
bool parse_query_string(const string& query, map<string, string>& params) FL_NO_EXCEPT {
    if (query.empty() || query[0] != '?') return true;

    vector<string> pairs = split(query.substr(1), '&');
    for (const auto& pair : pairs) {
        size_t eq_pos = pair.find('=');
        if (eq_pos != string::npos) {
            string key = pair.substr(0, eq_pos);
            string value = pair.substr(eq_pos + 1);
            if (!params.try_set(key, fl::move(value))) return false;
        }
    }
    return true;
}

// Helper: Strictly parse unsigned decimal Content-Length without overflow.
// Bounded to min(size_t::max, u32::max) so 2^32+5 is refused with 400
// consistently on both 32-bit MCUs and 64-bit hosts.
bool parse_content_length(const string& str, size_t& out) FL_NO_EXCEPT {
    if (str.empty()) return false;

    const size_t sizeMax = (fl::numeric_limits<size_t>::max)();
    const size_t u32Max = static_cast<size_t>((fl::numeric_limits<u32>::max)());
    const size_t maxVal = sizeMax < u32Max ? sizeMax : u32Max;
    size_t value = 0;
    for (size_t i = 0; i < str.size(); ++i) {
        char c = str[i];
        if (c < '0' || c > '9') {
            return false;
        }
        size_t digit = static_cast<size_t>(c - '0');
        if (value > (maxVal - digit) / 10) {
            return false;
        }
        value = value * 10 + digit;
    }

    out = value;
    return true;
}

// Helper: Get HTTP status text
const char* status_text(int code) FL_NO_EXCEPT {
    switch (code) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 500: return "Internal Server Error";
        default: return "Unknown";
    }
}

// Helper: Set socket to non-blocking mode
bool set_nonblocking(int fd) FL_NO_EXCEPT {
#ifdef FL_IS_WIN
    u_long mode = 1;
    return ioctlsocket(fd, FIONBIO, &mode) == 0;
#else
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags == -1) return false;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) != -1;
#endif
}

} // anonymous namespace

//==============================================================================
// Request implementation
//==============================================================================

optional<string> Request::header(const string& name) const FL_NO_EXCEPT {
    for (auto it = mHeaders.begin(); it != mHeaders.end(); ++it) {
        if (iequals(it->first, name)) {
            return it->second;
        }
    }
    return nullopt;
}

optional<string> Request::query(const string& param) const FL_NO_EXCEPT {
    auto it = mQuery.find(param);
    if (it != mQuery.end()) {
        return it->second;
    }
    return nullopt;
}

//==============================================================================
// Response implementation
//==============================================================================

Response::Response() FL_NO_EXCEPT {
    header("Content-Type", "text/plain");
}

Response& Response::status(int code) FL_NO_EXCEPT {
    mStatusCode = mHeaderFailed ? 500 : code;
    return *this;
}

Response& Response::header(const string& name, const string& value) FL_NO_EXCEPT {
    if (!mHeaders.try_set(name, string(value))) {
        mHeaderFailed = true;
        mStatusCode = 500;
    }
    return *this;
}

Response& Response::body(const string& content) FL_NO_EXCEPT {
    mBody = content;
    return *this;
}

Response& Response::json(const class json& data) FL_NO_EXCEPT {
    mBody = data.to_string();
    header("Content-Type", "application/json");
    return *this;
}

Response Response::ok(const string& body) FL_NO_EXCEPT {
    Response resp;
    resp.status(200).body(body);
    return resp;
}

Response Response::not_found() FL_NO_EXCEPT {
    Response resp;
    resp.status(404).body("Not Found\n");
    return resp;
}

Response Response::bad_request(const string& message) FL_NO_EXCEPT {
    Response resp;
    resp.status(400).body(message + "\n");
    return resp;
}

Response Response::internal_error(const string& message) FL_NO_EXCEPT {
    Response resp;
    resp.status(500).body(message + "\n");
    return resp;
}

string Response::to_string() const FL_NO_EXCEPT {
    string result;

    // Status line
    result += "HTTP/1.0 ";
    result += fl::to_string(mStatusCode);
    result += " ";
    result += status_text(mStatusCode);
    result += "\r\n";

    // Headers
    for (auto it = mHeaders.begin(); it != mHeaders.end(); ++it) {
        result += it->first + ": " + it->second + "\r\n";
    }

    // Content-Length (auto-calculated)
    result += "Content-Length: " + fl::to_string(mBody.size()) + "\r\n";

    // End of headers
    result += "\r\n";

    // Body
    result += mBody;

    return result;
}

//==============================================================================
// HttpServer implementation
//==============================================================================

Server::Server() FL_NO_EXCEPT {
    // Register as engine event listener for automatic cleanup on exit
    EngineEvents::addListener(this);
}

Server::~Server() FL_NO_EXCEPT {
    // Unregister from engine events
    EngineEvents::removeListener(this);
    stop();
}

void Server::onExit() FL_NO_EXCEPT {
    // Automatically stop server on engine shutdown
    stop();
}

bool Server::start(int port) FL_NO_EXCEPT {
    if (mRunning) {
        mLastError = "Server already running";
        return false;
    }

    if (!setup_listen_socket(port)) {
        return false;
    }

    mPort = port;
    mRunning = true;
    mLastError.clear();

    // Register with async system for automatic updates
    if (!mAsyncRunner) {
        mAsyncRunner = fl::make_unique<ServerAsyncRunner>(this);
        task::Executor::instance().register_runner(mAsyncRunner.get());
    }

    return true;
}

void Server::stop() FL_NO_EXCEPT {
    if (!mRunning) return;

    // Unregister from async system
    if (mAsyncRunner) {
        task::Executor::instance().unregister_runner(mAsyncRunner.get());
        mAsyncRunner.reset();
    }

    // Close all client connections
    for (auto& client : mClientSockets) {
        if (client.fd != -1) {
            close(client.fd);
        }
    }
    mClientSockets.clear();

    // Close listen socket
    if (mListenSocket != -1) {
        close(mListenSocket);
        mListenSocket = -1;
    }

    // Free route handlers to prevent leaks when server lives in a shared library
    // (LSAN runs before shared library static destructors)
    mRoutes.clear();

    mRunning = false;
}

void Server::route(const string& method, const string& path, RouteHandler handler) FL_NO_EXCEPT {
    mRoutes.push_back({method, path, handler});
}

void Server::get(const string& path, RouteHandler handler) FL_NO_EXCEPT {
    route("GET", path, handler);
}

void Server::post(const string& path, RouteHandler handler) FL_NO_EXCEPT {
    route("POST", path, handler);
}

void Server::put(const string& path, RouteHandler handler) FL_NO_EXCEPT {
    route("PUT", path, handler);
}

void Server::del(const string& path, RouteHandler handler) FL_NO_EXCEPT {
    route("DELETE", path, handler);
}

size_t Server::update() FL_NO_EXCEPT {
    if (!mRunning) return 0;

    accept_connections();
    cleanup_stale_connections();
    return process_requests();
}

bool Server::setup_listen_socket(int port) FL_NO_EXCEPT {
    // Create socket (initialization handled by socket wrapper)
    mListenSocket = socket(AF_INET, SOCK_STREAM, 0);
    if (mListenSocket < 0) {
        mLastError = "Failed to create socket";
        return false;
    }

    // Set socket options
    int opt = 1;
    if (setsockopt(mListenSocket, SOL_SOCKET, SO_REUSEADDR,
                   (const char*)(&opt), sizeof(opt)) < 0) {
        close(mListenSocket);
        mListenSocket = -1;
        mLastError = "Failed to set SO_REUSEADDR";
        return false;
    }

    // Set non-blocking
    if (!set_nonblocking(mListenSocket)) {
        close(mListenSocket);
        mListenSocket = -1;
        mLastError = "Failed to set non-blocking mode";
        return false;
    }

    // Bind socket
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(static_cast<u16>(port));

    if (bind(mListenSocket, (sockaddr*)(&addr), sizeof(addr)) < 0) {
        close(mListenSocket);
        mListenSocket = -1;
        mLastError = "Failed to bind to port";
        return false;
    }

    // Listen
    if (listen(mListenSocket, 5) < 0) {
        close(mListenSocket);
        mListenSocket = -1;
        mLastError = "Failed to listen on socket";
        return false;
    }

    return true;
}

void Server::accept_connections() FL_NO_EXCEPT {
    sockaddr_in client_addr{};
    socklen_t addr_len = sizeof(client_addr);

    // Accept all pending connections (non-blocking)
    while (true) {
        int client_fd = accept(mListenSocket,
                              (sockaddr*)(&client_addr),
                              &addr_len);

        if (client_fd < 0) {
#ifdef FL_IS_WIN
            if (WSAGetLastError() == SOCKET_ERROR_WOULD_BLOCK) break;
#else
            if (errno == EWOULDBLOCK || errno == EAGAIN) break;
#endif
            // Other error - log and continue
            break;
        }

        // Set client socket to non-blocking
        if (!set_nonblocking(client_fd)) {
            close(client_fd);
            continue;
        }

        // Add to client list
        ClientConnection client;
        client.fd = client_fd;
        client.connect_time = fl::platforms::millis();
        mClientSockets.push_back(client);
    }
}

size_t Server::process_requests() FL_NO_EXCEPT {
    size_t requests_processed = 0;

    // Process all clients (iterate backwards to allow removal)
    for (size_t i = mClientSockets.size(); i > 0; --i) {
        size_t index = i - 1;
        ClientConnection& client = mClientSockets[index];

        // Try to read request
        optional<Request> req = read_request(client);
        if (client.badRequest) {
            send_response(client.fd, Response::bad_request("Invalid or unreadable request"));
            close_client(index);
            requests_processed++;
            continue;
        }
        if (!req) {
            continue; // No complete request yet
        }

        // Find handler
        optional<RouteHandler> handler = find_handler(req->method(), req->path());

        Response resp;
        if (handler) {
            // Call handler
            resp = (*handler)(*req);
        } else {
            // No handler found - 404
            resp = Response::not_found();
        }

        // Send response
        send_response(client.fd, resp);

        // Close connection (HTTP/1.0 - no keep-alive)
        close_client(index);

        requests_processed++;
    }

    return requests_processed;
}

optional<Request> Server::read_request(ClientConnection& client) FL_NO_EXCEPT {
    // Read data from socket
    char buffer[4096];

#ifdef FL_IS_WIN
    int bytes = recv(client.fd, buffer, sizeof(buffer), 0);
    if (bytes <= 0) {
        if (WSAGetLastError() != SOCKET_ERROR_WOULD_BLOCK) {
            return nullopt; // Connection closed or error
        }
        return nullopt; // No data yet
    }
#else
    ssize_t bytes = recv(client.fd, buffer, sizeof(buffer), MSG_DONTWAIT);
    if (bytes <= 0) {
        if (errno != EWOULDBLOCK && errno != EAGAIN) {
            return nullopt; // Connection closed or error
        }
        return nullopt; // No data yet
    }
#endif

    const size_t buffered = client.buffer.size();
    client.buffer.append(buffer, static_cast<size_t>(bytes));
    if (client.buffer.size() != buffered + static_cast<size_t>(bytes)) {
        client.badRequest = true; // out of memory: these bytes are lost
        return nullopt;
    }

    // Check if we have complete HTTP request (ends with \r\n\r\n)
    size_t header_end = client.buffer.find("\r\n\r\n");
    if (header_end == string::npos) {
        return nullopt; // Headers not complete yet
    }

    // Parse request
    Request req;

    // Split into lines
    string header_section = client.buffer.substr(0, header_end);
    vector<string> lines = split(header_section, '\n');

    if (lines.empty()) {
        client.badRequest = true;
        return nullopt;
    }

    // Parse request line: "GET /path HTTP/1.1\r"
    string request_line = trim(lines[0]);
    vector<string> parts = split(request_line, ' ');
    if (parts.size() < 3) {
        client.badRequest = true;
        return nullopt;
    }

    req.mMethod = parts[0];

    // Split path and query string
    string full_path = parts[1];
    size_t query_pos = full_path.find('?');
    if (query_pos != string::npos) {
        req.mPath = full_path.substr(0, query_pos);
        if (!parse_query_string(full_path.substr(query_pos), req.mQuery)) {
            client.badRequest = true;
            return nullopt;
        }
    } else {
        req.mPath = full_path;
    }

    req.mHttpVersion = parts[2];

    // Parse headers
    bool has_content_length = false;
    bool has_transfer_encoding = false;
    size_t content_length_val = 0;
    for (size_t i = 1; i < lines.size(); ++i) {
        string line = trim(lines[i]);
        if (line.empty()) continue;

        size_t colon_pos = line.find(':');
        if (colon_pos != string::npos) {
            string name = trim(line.substr(0, colon_pos));
            string value = trim(line.substr(colon_pos + 1));
            if (iequals(name, "Transfer-Encoding")) {
                has_transfer_encoding = true;
            } else if (iequals(name, "Content-Length")) {
                size_t parsed_len = 0;
                if (!parse_content_length(value, parsed_len) ||
                    (has_content_length && parsed_len != content_length_val)) {
                    client.badRequest = true;
                    return nullopt;
                }
                has_content_length = true;
                content_length_val = parsed_len;
            }
            if (!req.mHeaders.try_set(name, fl::move(value))) {
                client.badRequest = true;
                return nullopt;
            }
        }
    }

    if (has_content_length && has_transfer_encoding) {
        client.badRequest = true;
        return nullopt;
    }

    // Read body if Content-Length present
    if (has_content_length) {
        size_t body_start = header_end + 4;
        if (client.buffer.size() - body_start < content_length_val) {
            return nullopt; // Body not complete yet
        }
        if (content_length_val > 0) {
            req.mBody = client.buffer.substr(body_start, content_length_val);
        }
    }

    return req;
}

bool Server::send_response(int client_fd, const Response& response) FL_NO_EXCEPT {
    string data = response.to_string();
    const char* ptr = data.c_str();
    size_t remaining = data.size();

    while (remaining > 0) {
#ifdef FL_IS_WIN
        int sent = send(client_fd, ptr, static_cast<int>(remaining), 0);
#else
        ssize_t sent = send(client_fd, ptr, remaining, 0);
#endif

        if (sent <= 0) {
            return false;
        }

        ptr += sent;
        remaining -= static_cast<size_t>(sent);
    }

    return true;
}

optional<RouteHandler> Server::find_handler(const string& method, const string& path) const FL_NO_EXCEPT {
    for (const auto& entry : mRoutes) {
        if (entry.method == method && entry.path == path) {
            return entry.handler;
        }
    }
    return nullopt;
}

void Server::close_client(size_t index) FL_NO_EXCEPT {
    if (index >= mClientSockets.size()) return;

    close(mClientSockets[index].fd);
    mClientSockets.erase(mClientSockets.begin() + static_cast<ptrdiff_t>(index));
}

void Server::cleanup_stale_connections() FL_NO_EXCEPT {
    u32 now = fl::platforms::millis();

    for (size_t i = mClientSockets.size(); i > 0; --i) {
        size_t index = i - 1;
        const ClientConnection& client = mClientSockets[index];

        if (now - client.connect_time > CONNECTION_TIMEOUT_MS) {
            close_client(index);
        }
    }
}

} // namespace http
} // namespace asio
} // namespace fl

#elif defined(FL_IS_ESP32) && ESP_IDF_VERSION_4_OR_HIGHER

// ============================================================================
// ESP32 Implementation using esp_http_server.h (IDF 4.0+)
// ============================================================================

namespace fl {
namespace asio {
namespace http {

// ========== Main-task request marshaling (FastLED#3588) ==========
//
// Route handlers used to execute ON the esp_http_server task,
// concurrently with the main loop's fl:: object churn - reproducibly
// corrupting main-task heap objects on classic ESP32 under load.
// Requests are now marshaled: the httpd task extracts plain-C request
// data, queues it, and blocks on a semaphore; the main task (via the
// task::Executor pump) runs the fl:: handler and hands back a
// heap-allocated Response. No fl:: object is ever constructed or
// mutated off the main task.

namespace {

struct EspPendingRequest {
    Server* server;
    fl::size route_index;
    char method[8];
    char uri[160];
    char* body;         // fl::malloc'd raw body (may be null)
    fl::size body_len;
    Response* response; // filled by the main task
    SemaphoreHandle_t done;
    // Ownership handshake (the original stack-allocated design left a
    // DANGLING pointer in the queue when the 5 s handler wait timed
    // out — the runner then wrote through freed httpd stack memory).
    // 0 = queued, 1 = runner processing, 3 = abandoned by httpd.
    fl::atomic<int> state;
};

void espRequestCleanup(EspPendingRequest* item) {
    if (!item) return;
    if (item->response) {
        delete item->response; // ok bare allocation - see marshaling protocol
    }
    if (item->body) {
        fl::free(item->body);
    }
    if (item->done) {
        vSemaphoreDelete(item->done);
    }
    delete item; // ok bare allocation - see marshaling protocol
}

// FL_LINT_ALLOW_GLOBAL(constant-initialized ESP-IDF queue handle; Singleton<T> adds pointer storage and a branch without improving linker elision)
QueueHandle_t s_esp_request_queue = nullptr;

} // anonymous namespace

/// Runner pumped from the main task: executes queued route handlers.
class Server::ServerAsyncRunner : public task::Runner {
public:
    explicit ServerAsyncRunner(Server* server) : mServer(server) {}

    void update() FL_NO_EXCEPT override {
        if (!s_esp_request_queue) {
            return;
        }
        EspPendingRequest* item = nullptr;
        while (xQueueReceive(s_esp_request_queue, &item, 0) == pdTRUE) {
            if (!item) {
                continue;
            }
            int expected = 0;
            if (!item->state.compare_exchange_strong(expected, 1)) {
                // httpd side abandoned this request (its wait timed
                // out) — we own the cleanup.
                espRequestCleanup(item);
                continue;
            }
            Request fl_req;
            fl_req.mMethod = item->method;
            fl_req.mPath = item->uri;
            fl_req.mHttpVersion = "HTTP/1.1";
            if (item->body && item->body_len > 0) {
                fl_req.mBody = string(item->body, item->body_len);
            }
            Response* resp = new Response(); // ok bare allocation - freed via espRequestCleanup
            if (item->server && item->route_index < item->server->mRoutes.size()) {
                *resp = item->server->mRoutes[item->route_index].handler(fl_req);
            } else {
                *resp = Response::not_found();
            }
            item->response = resp;
            xSemaphoreGive(item->done);
        }
    }

    bool has_active_tasks() const FL_NO_EXCEPT override {
        return mServer && mServer->is_running();
    }

    size_t active_task_count() const FL_NO_EXCEPT override {
        return (mServer && mServer->is_running()) ? 1 : 0;
    }

private:
    Server* mServer;
};

// ========== ESP32 Helpers ==========

namespace {

// Map method string to httpd_method_t
httpd_method_t to_httpd_method(const string& method) {
    if (method == "GET") return HTTP_GET;
    if (method == "POST") return HTTP_POST;
    if (method == "PUT") return HTTP_PUT;
    if (method == "DELETE") return HTTP_DELETE;
    return HTTP_GET;
}

// Context passed to ESP-IDF URI handler callback
struct EspRouteContext {
    Server* server;
    size_t route_index;
};

// Forward declaration - implemented as Server static method for private access
esp_err_t esp_route_handler(httpd_req_t* req) FL_NO_EXCEPT;

} // anonymous namespace

// Static method on Server - has access to private members of Request/Response.
// Signature uses void* to avoid ESP-IDF types in header; cast to httpd_req_t* here.
// This is called from the ESP-IDF HTTP server task.
int Server::handle_esp_request(void* raw_req) FL_NO_EXCEPT {
    // Runs on the esp_http_server task. NO fl:: objects here - only
    // plain C extraction; the fl:: handler executes on the main task
    // (see ServerAsyncRunner::update, FastLED#3588).
    auto* req = static_cast<httpd_req_t*>(raw_req);
    auto* ctx = static_cast<EspRouteContext*>(req->user_ctx);
    if (!ctx || !ctx->server || !s_esp_request_queue) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No context");
        return ESP_FAIL;
    }

    EspPendingRequest* item = new EspPendingRequest(); // ok bare allocation - freed via espRequestCleanup by whichever side owns it last
    item->server = ctx->server;
    item->route_index = ctx->route_index;
    item->body = nullptr;
    item->body_len = 0;
    item->response = nullptr;
    item->method[0] = '\0';
    item->uri[0] = '\0';
    item->state.store(0);
    switch (req->method) {
        case HTTP_POST:   fl::strncpy(item->method, "POST", sizeof(item->method) - 1); break;
        case HTTP_PUT:    fl::strncpy(item->method, "PUT", sizeof(item->method) - 1); break;
        case HTTP_DELETE: fl::strncpy(item->method, "DELETE", sizeof(item->method) - 1); break;
        default:          fl::strncpy(item->method, "GET", sizeof(item->method) - 1); break;
    }
    fl::strncpy(item->uri, req->uri, sizeof(item->uri) - 1);
    // Strip query string from the path
    for (char* c = item->uri; *c; ++c) {
        if (*c == '?') { *c = '\0'; break; }
    }

    if (req->content_len > 0 && req->content_len <= 8192) {
        int total_len = static_cast<int>(req->content_len);
        char* buf = static_cast<char*>(fl::malloc(static_cast<fl::size>(total_len) + 1));
        if (buf) {
            int received = 0;
            while (received < total_len) {
                int ret = httpd_req_recv(req, buf + received, total_len - received);
                if (ret <= 0) {
                    break;
                }
                received += ret;
            }
            buf[received] = '\0';
            item->body = buf;
            item->body_len = static_cast<fl::size>(received);
        }
    }

    item->done = xSemaphoreCreateBinary();
    if (!item->done) {
        espRequestCleanup(item);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No memory");
        return ESP_FAIL;
    }

    if (xQueueSend(s_esp_request_queue, &item, pdMS_TO_TICKS(100)) != pdTRUE) {
        espRequestCleanup(item); // never queued — we own it
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Server busy");
        return ESP_FAIL;
    }

    esp_err_t result = ESP_OK;
    if (xSemaphoreTake(item->done, pdMS_TO_TICKS(5000)) != pdTRUE) {
        int expected = 0;
        if (item->state.compare_exchange_strong(expected, 3)) {
            // Runner has not started: it will see 'abandoned' and clean
            // up. We must NOT free — the pointer is still in the queue.
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Main loop busy");
            return ESP_FAIL;
        }
        // Runner won the race and is (or was) processing — wait for its
        // give, then fall through and serve normally.
        (void)xSemaphoreTake(item->done, portMAX_DELAY);
    }

    if (item->response) {
        Response* resp = item->response;
        char status_str[32];
        fl::snprintf(status_str, sizeof(status_str), "%d", resp->mStatusCode);
        httpd_resp_set_status(req, status_str);
        for (auto it = resp->mHeaders.begin(); it != resp->mHeaders.end(); ++it) {
            httpd_resp_set_hdr(req, it->first.c_str(), it->second.c_str());
        }
        httpd_resp_send(req, resp->mBody.c_str(), resp->mBody.size());
    } else {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No response");
        result = ESP_FAIL;
    }
    espRequestCleanup(item); // served — we own the cleanup
    return result;
}

namespace {

// ESP-IDF URI handler callback - delegates to Server::handle_esp_request
esp_err_t esp_route_handler(httpd_req_t* req) FL_NO_EXCEPT {
    return static_cast<esp_err_t>(Server::handle_esp_request(static_cast<void*>(req)));
}

} // anonymous namespace

// ========== Request implementation ==========

optional<string> Request::header(const string& name) const FL_NO_EXCEPT {
    for (auto it = mHeaders.begin(); it != mHeaders.end(); ++it) {
        if (it->first == name) {
            return it->second;
        }
    }
    return nullopt;
}

optional<string> Request::query(const string& param) const FL_NO_EXCEPT {
    auto it = mQuery.find(param);
    if (it != mQuery.end()) {
        return it->second;
    }
    return nullopt;
}

// ========== Response implementation ==========

Response::Response() FL_NO_EXCEPT {
    header("Content-Type", "text/plain");
}

Response& Response::status(int code) FL_NO_EXCEPT {
    mStatusCode = mHeaderFailed ? 500 : code;
    return *this;
}

Response& Response::header(const string& name, const string& value) FL_NO_EXCEPT {
    if (!mHeaders.try_set(name, string(value))) {
        mHeaderFailed = true;
        mStatusCode = 500;
    }
    return *this;
}

Response& Response::body(const string& content) FL_NO_EXCEPT {
    mBody = content;
    return *this;
}

Response& Response::json(const class json& data) FL_NO_EXCEPT {
    mBody = data.to_string();
    header("Content-Type", "application/json");
    return *this;
}

Response Response::ok(const string& body) FL_NO_EXCEPT {
    Response resp;
    resp.status(200).body(body);
    return resp;
}

Response Response::not_found() FL_NO_EXCEPT {
    Response resp;
    resp.status(404).body("Not Found\n");
    return resp;
}

Response Response::bad_request(const string& message) FL_NO_EXCEPT {
    Response resp;
    resp.status(400).body(message + "\n");
    return resp;
}

Response Response::internal_error(const string& message) FL_NO_EXCEPT {
    Response resp;
    resp.status(500).body(message + "\n");
    return resp;
}

string Response::to_string() const FL_NO_EXCEPT {
    // Not used on ESP32 (responses sent via httpd_resp_send)
    return mBody;
}

// ========== Server implementation (ESP32) ==========

// ESP32 stores httpd_handle_t and route contexts via mListenSocket as an opaque int
// and mClientSockets is unused. We use a static map for the httpd handle.

// We store the httpd_handle_t in a file-scoped variable since the Server class
// members (mListenSocket, mClientSockets) are typed for POSIX sockets.
// FL_LINT_ALLOW_GLOBAL(constant-initialized ESP-IDF server handle; Singleton<T> adds pointer storage and a branch without improving linker elision)
static httpd_handle_t s_esp_httpd = nullptr;
using EspRouteContexts = fl::vector<fl::unique_ptr<EspRouteContext>>;

// Initialize ownership only when HTTP is used; retain static backing storage.
static EspRouteContexts& espRouteContexts() FL_NO_EXCEPT {
    return fl::Singleton<EspRouteContexts>::instance();
}

Server::Server() FL_NO_EXCEPT {
    EngineEvents::addListener(this);
}

Server::~Server() FL_NO_EXCEPT {
    EngineEvents::removeListener(this);
    stop();
}

void Server::onExit() FL_NO_EXCEPT {
    stop();
}

bool Server::start(int port) FL_NO_EXCEPT {
    if (mRunning) {
        mLastError = "Server already running";
        return false;
    }

    if (!s_esp_request_queue) {
        s_esp_request_queue = xQueueCreate(4, sizeof(EspPendingRequest*));
    }
    if (!mAsyncRunner) {
        mAsyncRunner = fl::make_unique<ServerAsyncRunner>(this);
        task::Executor::instance().register_runner(mAsyncRunner.get());
    }

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = static_cast<u16>(port);
    if (mRoutes.size() > (fl::numeric_limits<u16>::max)()) {
        mLastError = "Too many HTTP routes";
        FL_WARN("[HTTP] Too many routes for ESP-IDF HTTP server");
        task::Executor::instance().unregister_runner(mAsyncRunner.get());
        mAsyncRunner.reset();
        return false;
    }
    if (mRoutes.size() > config.max_uri_handlers) {
        config.max_uri_handlers = static_cast<u16>(mRoutes.size());
    }
    // Route handlers execute ON the httpd task and run full fl::json /
    // fl::string / Response machinery. The IDF default stack (4 KB) is
    // not enough for that: overflows landed in adjacent heap blocks and
    // corrupted unrelated main-task objects (FastLED#3588 — classic
    // ESP32 crashed building RPC responses while a client hammered the
    // server). FreeRTOS heap-allocated task stacks give no early
    // warning, so size generously.
    config.stack_size = 8192;

    esp_err_t err = httpd_start(&s_esp_httpd, &config);
    if (err != ESP_OK) {
        mLastError = "httpd_start failed";
        FL_WARN("[HTTP] httpd_start failed: " << esp_err_to_name(err));
        task::Executor::instance().unregister_runner(mAsyncRunner.get());
        mAsyncRunner.reset();
        return false;
    }

    // Register all routes that were added before start()
    for (size_t i = 0; i < mRoutes.size(); ++i) {
        auto ctx = fl::make_unique<EspRouteContext>(EspRouteContext{this, i});

        httpd_uri_t uri_handler = {};
        uri_handler.uri = mRoutes[i].path.c_str();
        uri_handler.method = to_httpd_method(mRoutes[i].method);
        uri_handler.handler = esp_route_handler;
        uri_handler.user_ctx = ctx.get();

        esp_err_t reg_err = httpd_register_uri_handler(s_esp_httpd, &uri_handler);
        if (reg_err != ESP_OK) {
            mLastError = "Failed to register route " + mRoutes[i].path;
            FL_WARN("[HTTP] Failed to register route " << mRoutes[i].path.c_str() << ": " << esp_err_to_name(reg_err));
            httpd_stop(s_esp_httpd);
            s_esp_httpd = nullptr;
            espRouteContexts().clear();
            task::Executor::instance().unregister_runner(mAsyncRunner.get());
            mAsyncRunner.reset();
            return false;
        }
        espRouteContexts().push_back(fl::move(ctx));
    }

    mPort = port;
    mRunning = true;
    mLastError.clear();

    FL_WARN("[HTTP] Server started on port " << port);
    return true;
}

void Server::stop() FL_NO_EXCEPT {
    if (!mRunning) return;

    // Stop the httpd first so no request can be queued mid-teardown,
    // then drain and unregister the main-task runner (FastLED#3588).
    if (s_esp_httpd) {
        httpd_stop(s_esp_httpd);
        s_esp_httpd = nullptr;
    }
    if (mAsyncRunner) {
        mAsyncRunner->update(); // serve any request already queued
        task::Executor::instance().unregister_runner(mAsyncRunner.get());
        mAsyncRunner.reset();
    }

    // Clean up route contexts (unique_ptr auto-deletes on clear)
    espRouteContexts().clear();

    // Free route handlers
    mRoutes.clear();

    mRunning = false;
    FL_WARN("[HTTP] Server stopped");
}

void Server::route(const string& method, const string& path, RouteHandler handler) FL_NO_EXCEPT {
    mRoutes.push_back({method, path, handler});

    // If server is already running, register the route immediately
    if (mRunning && s_esp_httpd) {
        size_t idx = mRoutes.size() - 1;
        auto ctx = fl::make_unique<EspRouteContext>(EspRouteContext{this, idx});

        httpd_uri_t uri_handler = {};
        uri_handler.uri = mRoutes[idx].path.c_str();
        uri_handler.method = to_httpd_method(method);
        uri_handler.handler = esp_route_handler;
        uri_handler.user_ctx = ctx.get();

        httpd_register_uri_handler(s_esp_httpd, &uri_handler);
        espRouteContexts().push_back(fl::move(ctx));
    }
}

void Server::get(const string& path, RouteHandler handler) FL_NO_EXCEPT {
    route("GET", path, handler);
}

void Server::post(const string& path, RouteHandler handler) FL_NO_EXCEPT {
    route("POST", path, handler);
}

void Server::put(const string& path, RouteHandler handler) FL_NO_EXCEPT {
    route("PUT", path, handler);
}

void Server::del(const string& path, RouteHandler handler) FL_NO_EXCEPT {
    route("DELETE", path, handler);
}

size_t Server::update() FL_NO_EXCEPT {
    // ESP-IDF HTTP server runs in its own task, no polling needed
    return 0;
}

} // namespace http
} // namespace asio
} // namespace fl

#else // !FASTLED_HAS_NETWORKING && !(FL_IS_ESP32 && IDF4+)

// Stub implementation for platforms without networking (includes ESP32 IDF 3.x)
namespace fl {
namespace asio {
namespace http {

// Minimal definition for unique_ptr<ServerAsyncRunner> destruction
class Server::ServerAsyncRunner {};

optional<string> Request::header(const string&) const FL_NO_EXCEPT { return nullopt; }
optional<string> Request::query(const string&) const FL_NO_EXCEPT { return nullopt; }

Response::Response() FL_NO_EXCEPT = default;
Response& Response::status(int) FL_NO_EXCEPT { return *this; }
Response& Response::header(const string&, const string&) FL_NO_EXCEPT { return *this; }
Response& Response::body(const string&) FL_NO_EXCEPT { return *this; }
Response& Response::json(const class json&) FL_NO_EXCEPT { return *this; }

Response Response::ok(const string&) FL_NO_EXCEPT { return Response(); }
Response Response::not_found() FL_NO_EXCEPT { return Response(); }
Response Response::bad_request(const string&) FL_NO_EXCEPT { return Response(); }
Response Response::internal_error(const string&) FL_NO_EXCEPT { return Response(); }

string Response::to_string() const FL_NO_EXCEPT { return ""; }

Server::Server() FL_NO_EXCEPT {}
Server::~Server() FL_NO_EXCEPT = default;
void Server::onExit() FL_NO_EXCEPT {}
bool Server::start(int) FL_NO_EXCEPT { return false; }
void Server::stop() FL_NO_EXCEPT {}
void Server::route(const string&, const string&, RouteHandler) FL_NO_EXCEPT {}
void Server::get(const string&, RouteHandler) FL_NO_EXCEPT {}
void Server::post(const string&, RouteHandler) FL_NO_EXCEPT {}
void Server::put(const string&, RouteHandler) FL_NO_EXCEPT {}
void Server::del(const string&, RouteHandler) FL_NO_EXCEPT {}
size_t Server::update() FL_NO_EXCEPT { return 0; }

} // namespace http
} // namespace asio
} // namespace fl

#endif // FASTLED_HAS_NETWORKING
