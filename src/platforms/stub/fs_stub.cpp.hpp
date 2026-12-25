// IWYU pragma: private

#include "platforms/stub/fs_stub.hpp"
#include "fl/stl/noexcept.h"

#ifdef FASTLED_TESTING

namespace fl {

// Global variable to store test root path for stub platform
// FL_LINT_ALLOW_GLOBAL(FASTLED_TESTING only: SD root directory set by host tests; never in device firmware)
fl::string g_stub_fs_root_path;

// Function to set test root path for stub platform
void setTestFileSystemRoot(const char* root_path) FL_NO_EXCEPT {
    if (root_path) {
        g_stub_fs_root_path = root_path;
    } else {
        g_stub_fs_root_path.clear();
    }
}

// Getter for test root path for stub platform
const char* getTestFileSystemRoot() FL_NO_EXCEPT {
    return g_stub_fs_root_path.c_str();
}

// Root for `fl::getEmbeddedFs()`, kept separate from the SD root above.
// On a device those are two media, and a test that wrote to one and read
// from the other would pass here and fail on hardware if they shared a
// directory. Empty by default, which keeps the host result null (#4007).
// FL_LINT_ALLOW_GLOBAL(FASTLED_TESTING only: embedded-flash root directory set by host tests; never in device firmware)
fl::string g_stub_embedded_fs_root_path;

void setTestEmbeddedFileSystemRoot(const char* root_path) FL_NO_EXCEPT {
    if (root_path) {
        g_stub_embedded_fs_root_path = root_path;
    } else {
        g_stub_embedded_fs_root_path.clear();
    }
}

const char* getTestEmbeddedFileSystemRoot() FL_NO_EXCEPT {
    return g_stub_embedded_fs_root_path.c_str();
}

// Stub platform implementation that maps to real hard drive
FsImplPtr make_sdcard_filesystem(int cs_pin) FL_NO_EXCEPT {
    FASTLED_UNUSED(cs_pin);
    fl::shared_ptr<StubFileSystem> ptr = fl::make_shared<StubFileSystem>();
    if (!g_stub_fs_root_path.empty()) {
        ptr->setRootPath(g_stub_fs_root_path);
    }
    FsImplPtr out = ptr;
    return out;
}

} // namespace fl

#endif // FASTLED_TESTING