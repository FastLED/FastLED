/// @file platform_info.cpp
/// @brief Unit tests for fl::platformName(), fl::platformSdkVersion() and fl::serial_config helpers (#4720)

#include "test.h"
#include "fl/stl/cstring.h"
#include "fl/system/platform_info.h"
#include "fl/system/serial_config.h"

FL_TEST_FILE(FL_FILEPATH) {

FL_TEST_CASE("fl::platformName() reports Stub/Native on host") {
    const char* name = fl::platformName();
    FL_REQUIRE(name != nullptr);
    FL_CHECK_GT(fl::strlen(name), 0u);
    FL_CHECK_EQ(fl::strcmp(name, "Stub/Native"), 0);
}

FL_TEST_CASE("fl::platformSdkVersion() reports n/a on host") {
    const char* version = fl::platformSdkVersion();
    FL_REQUIRE(version != nullptr);
    FL_CHECK_EQ(fl::strcmp(version, "n/a"), 0);
}

FL_TEST_CASE("fl::serial_config helpers compile and are safe no-ops on host") {
    fl::serial_set_buffer_sizes(4096, 4096);
    fl::serial_set_tx_timeout_ms(0);
    fl::serial_set_tx_timeout_ms(100);
    FL_CHECK(true);
}

}  // FL_TEST_FILE
