#pragma once

#include "fl/stl/json.h"  // IWYU pragma: keep

// =============================================================================
// RPC System - Main Public API
// =============================================================================
//
// This header provides the complete typed RPC system for FastLED.
//
// PUBLIC API:
//   - fl::Rpc          : Main RPC registry class
//   - fl::RpcHandle<S> : Callable handle returned from method() registration
//
// EXAMPLE USAGE:
//
//   #include "fl/remote/rpc/rpc.h"
//
//   fl::Rpc rpc;
//
//   // Bind (register) method - simple (constructor style)
//   rpc.bind(Rpc::Config{"add", [](int a, int b) { return a + b; }});
//
//   // Bind method - simple (designated initializer style)
//   rpc.bind({.name = "add", .fn = [](int a, int b) { return a + b; }});
//
//   // With metadata - designated initializer style
//   rpc.bind({
//       .name = "multiply",
//       .fn = [](int a, int b) { return a * b; },
//       .params = {"a", "b"},
//       .description = "Multiplies two integers",
//       .tags = {"math"}
//   });
//
//   // With metadata - constructor style
//   rpc.bind(Rpc::Config{
//       "divide",                             // name
//       [](int a, int b) { return a / b; },   // function
//       {"dividend", "divisor"},              // params
//       "Divides two integers"                // description
//   });
//
//   // Group methods using dot notation for namespacing:
//   rpc.bind({"led.setBrightness", [](int b) { /* ... */ }});
//   rpc.bind({"led.setColor", [](int r, int g, int b) { /* ... */ }});
//   rpc.bind({"system.status", []() -> fl::string { return "ok"; }});
//
//   // Get by name and call later
//   auto addFn = rpc.get<int(int, int)>("add");
//   if (addFn) {  // Check if binding succeeded
//       int sum = addFn(5, 7);  // Call directly!
//   } else if (addFn.error() == fl::BindError::NotFound) {
//       // Method not registered
//   } else {  // fl::BindError::SignatureMismatch
//       // Method exists but signature doesn't match
//   }
//
//   // JSON-RPC transport
//   fl::json request = fl::json::parse(R"({"method":"add","params":[6,7],"id":1})");
//   fl::json response = rpc.handle(request);
//
//   // Schema generation (flat tuple format) - always available
//   fl::json schema = rpc.schema();      // Flat schema document
//   fl::json methods = rpc.methods();    // Flat method array
//
//   // Built-in rpc.discover method (always available)
//   fl::json request = fl::json::parse(R"({"method":"rpc.discover","id":1})");
//   fl::json response = rpc.handle(request);  // Returns flat schema
//
// =============================================================================

#include "fl/stl/json.h"  // IWYU pragma: keep
// Internal RPC headers
#include "fl/remote/rpc/rpc_handle.h"
#include "fl/remote/rpc/rpc_registry.h"
#include "fl/remote/rpc/rpc_mode.h"
#include "fl/remote/rpc/response_stream.h"
#include "fl/remote/rpc/runtime_rpc_binding.h"  // RuntimeRpcBinding (low-memory dispatch, #3246)
#include "fl/system/sketch_macros.h"             // FL_PLATFORM_HAS_LARGE_MEMORY

// STL headers required for public API
#include "fl/stl/stdint.h"
#include "fl/stl/string.h"
#include "fl/stl/vector.h"
#include "fl/stl/optional.h"
#include "fl/stl/expected.h"
#include "fl/stl/function.h"
#include "fl/stl/unordered_map.h"
#include "fl/stl/type_traits.h"
#include "fl/stl/initializer_list.h"  // IWYU pragma: keep
#include "fl/stl/noexcept.h"

namespace fl {

// Forward declarations
class ResponseSend;

// =============================================================================
// BindError - Error codes for bind() failures
// =============================================================================

enum class BindError {
    NotFound,          // No method registered with that name
    SignatureMismatch  // Method exists but signature doesn't match
};

// =============================================================================
// RPC Schema Types
// =============================================================================

/**
 * @brief Method parameter information
 */
struct ParamInfo {
    fl::string name;
    fl::string type;
};

/**
 * @brief Method information
 */
struct MethodInfo {
    fl::string name;
    fl::vector<ParamInfo> params;
    fl::string returnType;
    fl::string description;
    fl::vector<fl::string> tags;
};

// =============================================================================
// BindResult - Result wrapper for bind() operations
// =============================================================================

/// Wraps the result of binding to a method by name.
/// Contains either a callable function or a BindError indicating why binding failed.
/// Can be called directly like a function if binding succeeded.
template<typename Sig>
struct BindResult;

template<typename R, typename... Args>
struct BindResult<R(Args...)> {
    fl::expected<RpcFn<R(Args...)>, BindError> inner;

    /// Construct from expected
    BindResult(fl::expected<RpcFn<R(Args...)>, BindError> exp) FL_NO_EXCEPT : inner(fl::move(exp)) {}

    /// Construct from RpcFn (success case)
    BindResult(RpcFn<R(Args...)> fn) FL_NO_EXCEPT : inner(fl::expected<RpcFn<R(Args...)>, BindError>::success(fl::move(fn))) {}

    /// Check if binding succeeded
    bool has_value() const FL_NO_EXCEPT { return inner.has_value(); }
    bool ok() const FL_NO_EXCEPT { return inner.has_value(); }
    explicit operator bool() const FL_NO_EXCEPT { return inner.has_value(); }

    /// Get the callable (requires has_value())
    RpcFn<R(Args...)> value() const FL_NO_EXCEPT { return inner.value(); }
    RpcFn<R(Args...)>& value() FL_NO_EXCEPT { return inner.value(); }

    /// Get the error (undefined if has_value())
    BindError error() const FL_NO_EXCEPT { return inner.error(); }

    /// Access the underlying expected
    const fl::expected<RpcFn<R(Args...)>, BindError>& get() const FL_NO_EXCEPT { return inner; }

    /// Call the bound function directly (undefined behavior if binding failed)
    /// Always check ok() or has_value() before calling!
    R operator()(Args... args) const FL_NO_EXCEPT {
        return inner.value()(fl::forward<Args>(args)...);
    }
};

// =============================================================================
// Rpc - Main typed RPC registry
// =============================================================================
//
// The primary class for registering and invoking RPC methods.
// Methods can be registered with auto-deduced signatures and called either
// directly (via RpcHandle), by binding, or through JSON-RPC transport.

class Rpc {
public:
    /// Configuration for method registration with optional metadata.
    /// Name and function are required, metadata fields are optional.
    template<typename Callable>
    struct Config {
        fl::string name;                            ///< Method name (REQUIRED)
        Callable fn;                                ///< Function to register (REQUIRED)
        fl::RpcMode mode = fl::RpcMode::SYNC;       ///< Execution mode (SYNC or ASYNC, default SYNC)
        fl::vector<fl::string> params = {};         ///< Parameter names (optional)
        fl::string description = "";                ///< Method description (optional)
        fl::vector<fl::string> tags = {};           ///< Tags for grouping (optional)

        /// Constructor requiring name and function (metadata is optional)
        Config(fl::string n, Callable f, fl::RpcMode m = fl::RpcMode::SYNC)
            FL_NO_EXCEPT : name(fl::move(n)), fn(fl::move(f)), mode(m) {}

        /// Constructor with params
        Config(fl::string n, Callable f, fl::vector<fl::string> p, fl::RpcMode m = fl::RpcMode::SYNC)
            FL_NO_EXCEPT : name(fl::move(n)), fn(fl::move(f)), mode(m), params(fl::move(p)) {}

        /// Constructor with all fields
        Config(fl::string n,
               Callable f,
               fl::vector<fl::string> p,
               fl::string desc,
               fl::vector<fl::string> t = {},
               fl::RpcMode m = fl::RpcMode::SYNC)
            FL_NO_EXCEPT : name(fl::move(n)), fn(fl::move(f)), mode(m), params(fl::move(p)),
              description(fl::move(desc)), tags(fl::move(t)) {}
    };

    Rpc() FL_NO_EXCEPT = default;
    ~Rpc() FL_NO_EXCEPT = default;

    // Non-copyable but movable
    Rpc(const Rpc&) FL_NO_EXCEPT = delete;
    Rpc& operator=(const Rpc&) FL_NO_EXCEPT = delete;
    Rpc(Rpc&&) FL_NO_EXCEPT = default;
    Rpc& operator=(Rpc&&) FL_NO_EXCEPT = default;

    // =========================================================================
    // Response Sink for Async ACKs
    // =========================================================================

    /// Set response sink for sending ACK responses (used by async functions)
    void setResponseSink(fl::function<void(const fl::json&)> sink) FL_NO_EXCEPT;

    /// Set response stream sink for methods registered with bindStreaming().
    void setResponseStreamSink(fl::ResponseStreamSink sink) FL_NO_EXCEPT;

    /// Reports whether the stream sink currently reaches a transport. When
    /// unset, a configured stream sink is assumed live. rpc.discover streams
    /// only when it is live and otherwise returns its result inline.
    void setResponseStreamAvailable(fl::function<bool()> available) FL_NO_EXCEPT;

    // =========================================================================
    // Method Registration (Binding)
    // =========================================================================

    /// Bind a method with configuration (name, function, optional metadata).
    /// Supports dot notation for namespacing: "led.setBrightness", "system.status"
    /// Use get() to retrieve a callable if you need to invoke the method from C++ code.
    template<typename Callable>
    void bind(const Config<Callable>& config) FL_NO_EXCEPT {
        using Sig = typename callable_traits<typename decay<Callable>::type>::signature;
        RpcFn<Sig> wrapped(config.fn);
        registerMethod<Sig>(config.name.c_str(), wrapped, config.params, config.description, config.tags, config.mode);
    }

    /// Convenience overload: bind method by name, function, and optional mode
    template<typename Callable>
    void bind(const char* name, Callable fn, fl::RpcMode mode = fl::RpcMode::SYNC) FL_NO_EXCEPT {
        const Config<Callable> config{name, fl::move(fn), mode};
        // A truncated copy of the name is a refused allocation.
        if (fl::strcmp(config.name.c_str(), name) != 0) return;
        bind(config);
    }

    /// Bind async method with ResponseSend& parameter (for ASYNC/ASYNC_STREAM modes)
    /// Signature: void(ResponseSend&, const json&)
    /// The ResponseSend& parameter is automatically injected with request ID and response sink
    /// The json& parameter contains the raw JSON params from the request
    ///
    /// EXAMPLE:
    ///   rpc.bindAsync("longTask", [](ResponseSend& send, const json& params) {
    ///       // ACK already sent automatically
    ///       // Do work...
    ///       send.send(json::object().set("value", 42));  // Send result
    ///   });
    void bindAsync(const char* name,
                   fl::function<void(ResponseSend&, const json&)> fn,
                   fl::RpcMode mode = fl::RpcMode::ASYNC) FL_NO_EXCEPT;

    /// Bind a method that streams its JSON-RPC result directly to the transport.
    /// The callback writes only the `result` payload; the RPC layer writes the
    /// JSON-RPC envelope and request id.
    void bindStreaming(const char* name, fl::StreamingRpcHandler fn) FL_NO_EXCEPT;

    // =========================================================================
    // Method Retrieval
    // =========================================================================

    /// Get a registered method by name.
    /// Returns BindResult containing typed callable, or error if not found or signature mismatch.
    template<class Sig>
    BindResult<Sig> get(const char* name) const FL_NO_EXCEPT {
        fl::string key(name);
        auto it = mRegistry.find(key);
        if (it == mRegistry.end()) {
            return BindResult<Sig>(fl::expected<RpcFn<Sig>, BindError>::failure(BindError::NotFound));
        }
        if (detail::entryOf(it->second).mTypeTag != detail::TypeTag<Sig>::id()) {
            return BindResult<Sig>(fl::expected<RpcFn<Sig>, BindError>::failure(BindError::SignatureMismatch));
        }
        auto* holder = static_cast<detail::TypedCallableHolder<Sig>*>(
            detail::entryOf(it->second).mTypedCallable.get());
        if (!holder) {
            return BindResult<Sig>(fl::expected<RpcFn<Sig>, BindError>::failure(BindError::NotFound));
        }
        return BindResult<Sig>(holder->mFn);
    }

    /// Check if a method is registered (regardless of signature).
    bool has(const char* name) const FL_NO_EXCEPT {
        return mRegistry.find(fl::string(name)) != mRegistry.end();
    }

    /// Unbind (unregister) a previously registered method.
    /// Returns true if method was found and removed, false otherwise.
    bool unbind(const char* name) FL_NO_EXCEPT {
        fl::string key(name);
        auto it = mRegistry.find(key);
        if (it != mRegistry.end()) {
            mRegistry.erase(it);
            return true;
        }
        return false;
    }

    /// Clear all registered methods.
    void clear() FL_NO_EXCEPT {
        mRegistry.clear();
    }

    // =========================================================================
    // JSON-RPC Transport
    // =========================================================================

    /// Process a JSON-RPC request.
    /// Request format: {"method": "name", "params": [...], "id": ...}
    /// Response format: {"result": ..., "id": ...} or {"error": {...}, "id": ...}
    json handle(const json& request) FL_NO_EXCEPT;

    /// For notifications (no id), returns nullopt.
    fl::optional<json> handle_maybe(const json& request) FL_NO_EXCEPT;

    // =========================================================================
    // Schema and Discovery
    // =========================================================================

    /// Returns flat method array: [["name", "returnType", [["param1", "type1"], ...]], ...]
    /// Format: Array of method tuples optimized for low-memory devices.
    /// Each method is represented as: ["methodName", "returnType", [["param1", "type1"], ...]]
    json methods() const FL_NO_EXCEPT;

    /// Returns flat schema document.
    /// Format: {"schema": [["methodName", "returnType", [["param1", "type1"], ...]], ...]}
    /// The built-in "rpc.discover" method returns this schema.
    json schema() const FL_NO_EXCEPT;

#if FL_PLATFORM_HAS_LARGE_MEMORY
    /// Streams the same document as schema() one method at a time, so only
    /// a single method's params tree is live (FastLED #4899).
    void writeSchema(fl::JsonStreamWriter& writer) const FL_NO_EXCEPT;
#endif

    /// Returns number of registered methods.
    fl::size count() const FL_NO_EXCEPT {
        return mRegistry.size();
    }

    /// Returns list of unique tags used across all methods.
    fl::vector<fl::string> tags() const FL_NO_EXCEPT;

    // =========================================================================
    // Internal Registration (used by MethodBuilder)
    // =========================================================================

    template<class Sig>
    bool registerMethod(const char* name, RpcFn<Sig> fn,
                        const fl::vector<fl::string>& paramNames,
                        const fl::string& description,
                        const fl::vector<fl::string>& tags,
                        fl::RpcMode mode = fl::RpcMode::SYNC) FL_NO_EXCEPT {
        fl::string key(name);
        // An empty handler or a truncated name is a refused allocation.
        if (!fn || fl::strcmp(key.c_str(), name) != 0) {
            return false;
        }
        auto it = mRegistry.find(key);
        if (it != mRegistry.end()) {
            if (detail::entryOf(it->second).mTypeTag != detail::TypeTag<Sig>::id()) {
                return false;
            }
        }

        detail::RpcEntry entry;
        entry.mTypeTag = detail::TypeTag<Sig>::id();
        // Per-Sig dispatch fork (FastLED #3246). Low-memory targets pay only
        // a ~50-150 B trampoline per signature via RuntimeRpcBinding instead
        // of the ~2.1 KB TypedRpcBinding<Sig>::invokeWithReturn instantiation.
        // Large-memory targets keep the existing fast inline-dispatch path.
#if FL_PLATFORM_HAS_LARGE_MEMORY
        entry.mInvoker = fl::make_shared<detail::TypedInvoker<Sig>>(fn);
#else
        entry.mInvoker = detail::makeRuntimeRpcBinding(fn);
#endif
        entry.mTypedCallable = fl::make_shared<detail::TypedCallableHolder<Sig>>(fn);
#if FL_PLATFORM_HAS_LARGE_MEMORY
        // Schema generator construction gated on Low-memory targets per
        // FastLED #3081 / #3079. The schema generator is only consumed by
        // `rpc.discover` (also gated). Skipping it on Low-memory drops
        // `TypedSchemaGenerator<Sig>::params()` (~800 B per signature).
        entry.mSchemaGenerator = fl::make_shared<detail::TypedSchemaGenerator<Sig>>();
#endif
        entry.mDescription = description;
        entry.mTags = tags;
        entry.mMode = mode;
        if (!entry.isComplete() || !entry.mTypedCallable) {
            return false; // out of memory
        }

#if FL_PLATFORM_HAS_LARGE_MEMORY
        if (!paramNames.empty()) {
            entry.mSchemaGenerator->setParamNames(paramNames);
        }
#else
        (void)paramNames;
#endif

        return storeEntry(key, fl::move(entry));
    }

private:
    /// Adds or replaces a method. False if memory was refused; a method of that
    /// name that was there before then stays.
    bool storeEntry(const fl::string& key, detail::RpcEntry&& entry) FL_NO_EXCEPT {
#if FL_PLATFORM_HAS_LARGE_MEMORY
        auto slot = fl::make_shared<detail::RpcEntry>(fl::move(entry));
        return slot && mRegistry.try_set(key, fl::move(slot));
#else
        return mRegistry.try_set(key, fl::move(entry));
#endif
    }

    fl::unordered_map<fl::string, detail::RpcSlot> mRegistry;
    fl::function<void(const fl::json&)> mResponseSink;  // For sending ACK responses
#if FL_PLATFORM_HAS_LARGE_MEMORY
    fl::ResponseStreamSink mResponseStreamSink;
    fl::function<bool()> mResponseStreamAvailable;
#endif
};

// RpcFactory is kept as an alias for backwards compatibility
using RpcFactory = Rpc;

} // namespace fl
