// Test-only transport variant, compiled separately by tests/meson.build.
#if defined(FL_NATIVE_TLS_TEST_VARIANT) && defined(FASTLED_TESTING)
#include "tests/shared/native_tls_test.h"
#include "platforms/stub/openssl_loader.cpp.hpp"
#include "platforms/stub/tls_stream.cpp.hpp"
#include "fl/net/http/fetch_request.cpp.hpp"
#endif
