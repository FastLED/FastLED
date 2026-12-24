/// @file fl/net/world_clock/world_clock.cpp.hpp
/// @brief fl::net::WorldClock wrapper delegating to fl::platforms::IWorldClock,
///        plus the no-op NullWorldClock fallback on platforms without a native
///        network/NVS backend.

#include "fl/net/world_clock/world_clock.h"
#include "fl/net/world_clock/protocol.h"
#include "fl/stl/cstring.h"
#include "fl/stl/move.h"
#include "fl/stl/noexcept.h"
#include "fl/time/wall_clock.h"
#include "platforms/world_clock.h"

namespace fl {

namespace platforms {

IWorldClock::~IWorldClock() FL_DTOR_NOEXCEPT = default;

#ifndef FL_WORLD_CLOCK_HAS_PLATFORM_IMPL

class NullWorldClock : public IWorldClock {
  public:
    NullWorldClock() FL_NO_EXCEPT = default;
    ~NullWorldClock() FL_DTOR_NOEXCEPT override = default;

    bool begin(const fl::net::world_clock::Options&) FL_NO_EXCEPT override {
        return false;
    }

    bool beginWiFi(const char*, const char*,
                   const fl::net::world_clock::Options&) FL_NO_EXCEPT override {
        return false;
    }

    void stop() FL_NO_EXCEPT override {}
    void poll() FL_NO_EXCEPT override {}

    bool isTimeValid() const FL_NO_EXCEPT override {
        return fl::isUtcValid();
    }

    bool hasLocation() const FL_NO_EXCEPT override {
        return mSnapshot.mLocationValid;
    }

    i64 utcEpoch() const FL_NO_EXCEPT override {
        return fl::utcEpoch();
    }

    fl::GeoLocation location() const FL_NO_EXCEPT override {
        return mSnapshot.mLocation;
    }

    fl::net::world_clock::Snapshot snapshot() const FL_NO_EXCEPT override {
        fl::net::world_clock::Snapshot out = mSnapshot;
        out.mUtcEpoch = fl::utcEpoch();
        out.mTimeValid = fl::isUtcValid();
        return out;
    }

    fl::net::world_clock::Status status() const FL_NO_EXCEPT override {
        return mStatus;
    }

    bool setLocation(fl::GeoLocation loc, const char* posix_tz,
                     i32 utc_offset_sec, bool) FL_NO_EXCEPT override {
        if (!loc.isValid() ||
            utc_offset_sec < fl::net::world_clock::kMinUtcOffsetSec ||
            utc_offset_sec > fl::net::world_clock::kMaxUtcOffsetSec) {
            return false;
        }
        mSnapshot.mLocation = loc;
        mSnapshot.mLocationValid = true;
        mSnapshot.mLocationSource = fl::net::world_clock::Source::MANUAL;
        mSnapshot.mUtcOffsetSec = utc_offset_sec;
        mSnapshot.mPosixTz[0] = '\0';
        if (posix_tz) {
            const size_t n = fl::strlen(posix_tz);
            const size_t copy_n = n < (sizeof(mSnapshot.mPosixTz) - 1)
                                      ? n
                                      : (sizeof(mSnapshot.mPosixTz) - 1);
            fl::memcpy(mSnapshot.mPosixTz, posix_tz, copy_n);
            mSnapshot.mPosixTz[copy_n] = '\0';
        }
        return true;
    }

    void refreshLocation() FL_NO_EXCEPT override {}
    void onReady(fl::net::WorldClock::ReadyCallback) FL_NO_EXCEPT override {}
    void onStatus(fl::net::WorldClock::StatusCallback) FL_NO_EXCEPT override {}
    void onError(fl::net::WorldClock::ErrorCallback) FL_NO_EXCEPT override {}

  private:
    fl::net::world_clock::Snapshot mSnapshot;
    fl::net::world_clock::Status mStatus = fl::net::world_clock::Status::IDLE;
};

fl::shared_ptr<IWorldClock> platform_create_world_clock() FL_NO_EXCEPT {
    return fl::make_shared<NullWorldClock>();
}

fl::shared_ptr<IWorldClock> IWorldClock::create() FL_NO_EXCEPT {
    return platform_create_world_clock();
}

#endif  // !FL_WORLD_CLOCK_HAS_PLATFORM_IMPL

}  // namespace platforms

namespace net {

WorldClock::WorldClock() FL_NO_EXCEPT : mImpl(nullptr) {}

WorldClock::~WorldClock() FL_NO_EXCEPT = default;

bool WorldClock::begin(const world_clock::Options& options) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IWorldClock::create();
    }
    fl::shared_ptr<platforms::IWorldClock> impl = mImpl;
    return impl ? impl->begin(options) : false;
}

bool WorldClock::beginWiFi(const char* ssid, const char* wifi_pass,
                           const world_clock::Options& options) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IWorldClock::create();
    }
    fl::shared_ptr<platforms::IWorldClock> impl = mImpl;
    return impl ? impl->beginWiFi(ssid, wifi_pass, options) : false;
}

void WorldClock::stop() FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWorldClock> impl = mImpl;
    if (impl) {
        impl->stop();
    }
}

void WorldClock::poll() FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWorldClock> impl = mImpl;
    if (impl) {
        impl->poll();
    }
}

bool WorldClock::isTimeValid() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWorldClock> impl = mImpl;
    return impl ? impl->isTimeValid() : fl::isUtcValid();
}

bool WorldClock::hasLocation() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWorldClock> impl = mImpl;
    return impl ? impl->hasLocation() : false;
}

i64 WorldClock::utcEpoch() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWorldClock> impl = mImpl;
    return impl ? impl->utcEpoch() : fl::utcEpoch();
}

fl::GeoLocation WorldClock::location() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWorldClock> impl = mImpl;
    return impl ? impl->location() : fl::GeoLocation();
}

world_clock::Snapshot WorldClock::snapshot() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWorldClock> impl = mImpl;
    if (impl) {
        return impl->snapshot();
    }
    world_clock::Snapshot snap;
    snap.mUtcEpoch = fl::utcEpoch();
    snap.mTimeValid = fl::isUtcValid();
    return snap;
}

world_clock::Status WorldClock::status() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWorldClock> impl = mImpl;
    return impl ? impl->status() : world_clock::Status::IDLE;
}

bool WorldClock::setLocation(fl::GeoLocation loc, const char* posix_tz,
                             i32 utc_offset_sec, bool persist) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IWorldClock::create();
    }
    fl::shared_ptr<platforms::IWorldClock> impl = mImpl;
    return impl ? impl->setLocation(loc, posix_tz, utc_offset_sec, persist)
                : false;
}

void WorldClock::refreshLocation() FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWorldClock> impl = mImpl;
    if (impl) {
        impl->refreshLocation();
    }
}

void WorldClock::onReady(ReadyCallback cb) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IWorldClock::create();
    }
    fl::shared_ptr<platforms::IWorldClock> impl = mImpl;
    if (impl) {
        impl->onReady(fl::move(cb));
    }
}

void WorldClock::onStatus(StatusCallback cb) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IWorldClock::create();
    }
    fl::shared_ptr<platforms::IWorldClock> impl = mImpl;
    if (impl) {
        impl->onStatus(fl::move(cb));
    }
}

void WorldClock::onError(ErrorCallback cb) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IWorldClock::create();
    }
    fl::shared_ptr<platforms::IWorldClock> impl = mImpl;
    if (impl) {
        impl->onError(fl::move(cb));
    }
}

}  // namespace net
}  // namespace fl
