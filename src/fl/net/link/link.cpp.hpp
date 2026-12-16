/// @file fl/net/link/link.cpp.hpp
/// @brief fl::net::Link wrapper delegating to fl::platforms::ILink, plus the
///        no-op NullLink fallback on platforms without a native Link backend.
///
/// Keeping NullLink in this dedicated translation unit (`fl/build/fl.net.link+.cpp`)
/// instead of `platforms+.cpp` guarantees 0 bytes of Link code enter `platforms+.o`
/// on every platform (AVR, ARM, ESP32, WASM, host) when a sketch does not reference
/// `fl::net::Link`.

#include "fl/net/link/link.h"
#include "fl/log/log.h"
#include "fl/stl/noexcept.h"
#include "platforms/link.h"

namespace fl {

namespace platforms {

ILink::~ILink() FL_DTOR_NOEXCEPT = default;

#ifndef FL_LINK_HAS_PLATFORM_IMPL

class NullLink : public ILink {
public:
    NullLink() FL_NO_EXCEPT = default;
    ~NullLink() FL_DTOR_NOEXCEPT override = default;

    bool begin(const fl::net::link::Options&) FL_NO_EXCEPT override {
        FL_WARN("FastLED Link not supported on this platform");
        return false;
    }

    bool beginWiFi(const char*, const char*,
                   const fl::net::link::Options&) FL_NO_EXCEPT override {
        FL_WARN("FastLED Link not supported on this platform");
        return false;
    }

    void stop() FL_NO_EXCEPT override {}
    void poll() FL_NO_EXCEPT override {}

    void onProgress(fl::function<void(size_t, size_t)>) FL_NO_EXCEPT override {}
    void onError(fl::function<void(const char*)>) FL_NO_EXCEPT override {}
    void onStatus(fl::function<void(fl::net::link::Status)>) FL_NO_EXCEPT override {}
    void onBeforeReboot(fl::function<void()>) FL_NO_EXCEPT override {}

    bool isConnected() const FL_NO_EXCEPT override { return false; }
    bool isClaimed() const FL_NO_EXCEPT override { return false; }
    fl::net::link::Status status() const FL_NO_EXCEPT override {
        return fl::net::link::Status::IDLE;
    }
};

fl::shared_ptr<ILink> platform_create_link() FL_NO_EXCEPT {
    return fl::make_shared<NullLink>();
}

fl::shared_ptr<ILink> ILink::create() FL_NO_EXCEPT {
    return platform_create_link();
}

#endif  // !FL_LINK_HAS_PLATFORM_IMPL

}  // namespace platforms

namespace net {

Link::Link() FL_NO_EXCEPT : mImpl(nullptr) {}

Link::~Link() FL_NO_EXCEPT = default;

bool Link::begin(const link::Options& options) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::ILink::create();
    }
    fl::shared_ptr<platforms::ILink> impl = mImpl;
    if (!impl) {
        return false;
    }
    return impl->begin(options);
}

bool Link::beginWiFi(const char* ssid, const char* wifi_pass,
                     const link::Options& options) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::ILink::create();
    }
    fl::shared_ptr<platforms::ILink> impl = mImpl;
    if (!impl) {
        return false;
    }
    return impl->beginWiFi(ssid, wifi_pass, options);
}

void Link::stop() FL_NO_EXCEPT {
    fl::shared_ptr<platforms::ILink> impl = mImpl;
    if (impl) {
        impl->stop();
    }
}

void Link::poll() FL_NO_EXCEPT {
    if (mImpl) {
        mImpl->poll();
    }
}

void Link::onProgress(ProgressCallback callback) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::ILink::create();
    }
    if (!mImpl) {
        return;
    }
    mImpl->onProgress(callback);
}

void Link::onError(ErrorCallback callback) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::ILink::create();
    }
    if (!mImpl) {
        return;
    }
    mImpl->onError(callback);
}

void Link::onStatus(StatusCallback callback) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::ILink::create();
    }
    if (!mImpl) {
        return;
    }
    mImpl->onStatus(callback);
}

void Link::onBeforeReboot(BeforeRebootCallback callback) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::ILink::create();
    }
    if (!mImpl) {
        return;
    }
    mImpl->onBeforeReboot(callback);
}

bool Link::isConnected() const FL_NO_EXCEPT {
    return mImpl ? mImpl->isConnected() : false;
}

bool Link::isClaimed() const FL_NO_EXCEPT {
    return mImpl ? mImpl->isClaimed() : false;
}

link::Status Link::status() const FL_NO_EXCEPT {
    return mImpl ? mImpl->status() : link::Status::IDLE;
}

}  // namespace net
}  // namespace fl
