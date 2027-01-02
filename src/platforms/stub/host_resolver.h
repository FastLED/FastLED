// IWYU pragma: private
#pragma once
#include "platforms/is_platform.h"
#ifdef FASTLED_HAS_NETWORKING

#include "fl/stl/int.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/string.h"
#include "fl/stl/noexcept.h"
namespace fl { namespace platforms {
// A timed-out request can release its resolver while the DNS worker finishes.
class HostResolver {
public:
    HostResolver() FL_NO_EXCEPT;
    ~HostResolver() FL_NO_EXCEPT;
    void start(const fl::string& host) FL_NO_EXCEPT;
    bool started() const FL_NO_EXCEPT;
    bool ready() const FL_NO_EXCEPT;
    bool ok() const FL_NO_EXCEPT;
    fl::u32 address() const FL_NO_EXCEPT;
private:
    struct Result;
    fl::shared_ptr<Result> mResult;
    bool mStarted = false;
};
} } // namespace fl::platforms

#endif // FASTLED_HAS_NETWORKING
