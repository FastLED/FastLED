// IWYU pragma: private
#pragma once
#include "platforms/is_platform.h"
#ifdef FASTLED_HAS_NETWORKING

#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/span.h"
#include "fl/stl/string.h"
namespace fl { namespace platforms {
class TlsStreamImpl;
// Host-only verified TLS stream. A negative Again result yields to update().
class TlsStream {
public:
    static constexpr int Again = -2;
    TlsStream() FL_NO_EXCEPT;
    ~TlsStream() FL_NO_EXCEPT;
    TlsStream(const TlsStream&) = delete;
    TlsStream& operator=(const TlsStream&) = delete;
    void begin(int fd, const fl::string& host) FL_NO_EXCEPT;
    bool ready() const FL_NO_EXCEPT;
    bool started() const FL_NO_EXCEPT;
    int handshake() FL_NO_EXCEPT;
    int read(fl::span<char> out) FL_NO_EXCEPT;
    int write(fl::span<const char> data) FL_NO_EXCEPT;
    const char* error() const FL_NO_EXCEPT;
private:
    fl::shared_ptr<TlsStreamImpl> mImpl;
};
} } // namespace fl::platforms

#endif // FASTLED_HAS_NETWORKING
