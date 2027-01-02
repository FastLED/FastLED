#pragma once
#include "platforms/is_platform.h"
#ifdef FASTLED_HAS_NETWORKING

// IWYU pragma: private
#include "platforms/stub/host_resolver.h"
#include "fl/stl/noexcept.h"

#include "fl/stl/atomic.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/string.h"
#ifdef FL_IS_WIN
#include "platforms/win/socket_win.h"
#else
#include <netdb.h> // IWYU pragma: keep
#include <netinet/in.h> // IWYU pragma: keep
#endif
#include "fl/stl/thread.h"

namespace fl { namespace platforms {
struct HostResolver::Result {
    fl::atomic<bool> ready{false};
    bool ok = false;
    fl::u32 address = 0;
};
HostResolver::HostResolver() FL_NO_EXCEPT = default;
HostResolver::~HostResolver() FL_NO_EXCEPT = default;
void HostResolver::start(const fl::string& host) FL_NO_EXCEPT {
    mStarted = true;
    mResult = fl::make_shared<Result>();
    if (!mResult) return;
    auto result = mResult;
    fl::thread([result, host]() {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* addresses = nullptr;
        if (getaddrinfo(host.c_str(), nullptr, &hints, &addresses) == 0 && addresses) {
            result->address = static_cast<sockaddr_in*>(static_cast<void*>(addresses->ai_addr))->sin_addr.s_addr;
            result->ok = true;
        }
        if (addresses) freeaddrinfo(addresses);
        result->ready.store(true);
    }).detach();
}
bool HostResolver::started() const FL_NO_EXCEPT { return mStarted; }
bool HostResolver::ready() const FL_NO_EXCEPT { return mStarted && (!mResult || mResult->ready.load()); }
bool HostResolver::ok() const FL_NO_EXCEPT { return mResult && ready() && mResult->ok; }
fl::u32 HostResolver::address() const FL_NO_EXCEPT { return mResult ? mResult->address : 0; }
} } // namespace fl::platforms

#endif // FASTLED_HAS_NETWORKING
