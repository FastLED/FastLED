#pragma once

#include "fl/stl/json.h"
#include "fl/stl/stdint.h"  // IWYU pragma: keep
#include "fl/stl/string.h"
#include "fl/stl/vector.h"
#include "fl/stl/function.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/unordered_map.h"  // IWYU pragma: keep
#include "fl/remote/rpc/rpc_invokers.h"  // IWYU pragma: keep
#include "fl/remote/rpc/rpc_mode.h"
#include "fl/remote/rpc/response_stream.h"
#include "fl/system/sketch_macros.h"
#include "fl/stl/noexcept.h"

namespace fl {

// Forward declaration
class ResponseSend;

namespace detail {

// =============================================================================
// CallableHolderBase - Type-erased holder for typed callables
// =============================================================================

struct CallableHolderBase {
    virtual ~CallableHolderBase() FL_NO_EXCEPT = default;
};

// =============================================================================
// TypedCallableHolder - Holds a typed callable
// =============================================================================

template<typename Sig>
struct TypedCallableHolder : CallableHolderBase {
    fl::function<Sig> mFn;
    TypedCallableHolder(fl::function<Sig> fn) FL_NO_EXCEPT : mFn(fn) {}
};

// =============================================================================
// RpcEntry - Registry entry containing method metadata and invokers
// =============================================================================

struct RpcEntry {
    const void* mTypeTag = nullptr;
    fl::shared_ptr<ErasedInvoker> mInvoker;
    fl::shared_ptr<CallableHolderBase> mTypedCallable;
    fl::shared_ptr<ErasedSchemaGenerator> mSchemaGenerator;
    fl::string mDescription;
    fl::vector<fl::string> mTags;
    fl::RpcMode mMode = fl::RpcMode::SYNC;  // Default to synchronous

    // For response-aware async methods (with ResponseSend& parameter)
    fl::function<void(ResponseSend&, const json&)> mResponseAwareFn;
    bool mIsResponseAware = false;

#if FL_PLATFORM_HAS_LARGE_MEMORY
    // For streamed sync methods that write their JSON-RPC result directly.
    StreamingRpcHandler mStreamingFn;
    bool mIsStreaming = false;
#endif

    /// False if an allocation the dispatcher dereferences was refused.
    bool isComplete() const FL_NO_EXCEPT {
#if FL_PLATFORM_HAS_LARGE_MEMORY
        if (!mSchemaGenerator) return false;
#endif
        return static_cast<bool>(mInvoker);
    }
};

// =============================================================================
// RpcSlot - What the method table stores for each method
// =============================================================================

#if FL_PLATFORM_HAS_LARGE_MEMORY
// A pointer, never null. An entry is over 300 bytes: with the entries inside,
// the table for 120 methods was one block of 96 KB, half of it empty (#5803).
using RpcSlot = fl::shared_ptr<RpcEntry>;
// A call keeps its entry alive, so that a method may unbind or replace itself.
using RpcSlotRef = const RpcSlot;
inline const RpcEntry& entryOf(const RpcSlot& slot) FL_NO_EXCEPT { return *slot; }
#else
using RpcSlot = RpcEntry;
using RpcSlotRef = const RpcEntry&;
inline const RpcEntry& entryOf(const RpcSlot& slot) FL_NO_EXCEPT { return slot; }
#endif

// =============================================================================
// makeJsonRpcError - Helper to create JSON-RPC error responses
// =============================================================================

inline json makeJsonRpcError(int code, const fl::string& message, const json& id) FL_NO_EXCEPT {
    json response = json::object();
    response.set("jsonrpc", "2.0");

    json error = json::object();
    error.set("code", code);
    error.set("message", message);
    response.set("error", error);

    if (id.has_value()) {
        response.set("id", id);
    }

    return response;
}

} // namespace detail
} // namespace fl
