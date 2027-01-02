#include "test.h"
#include "platforms/wasm/micros.h"
FL_TEST_FILE(FL_FILEPATH) {
FL_TEST_CASE("WASM epoch clock advances and wraps at 32 bits") {
    const double epoch = 1800000000000.0;
    fl::u32 first = fl::platforms::wasm_wrapping_micros(epoch);
    fl::u32 next = fl::platforms::wasm_wrapping_micros(epoch + 1.0);
    FL_CHECK_EQ(next - first, 1000u);
    FL_CHECK_EQ(fl::platforms::wasm_wrapping_micros(4294967.296), 0u);
    FL_CHECK_EQ(fl::platforms::wasm_wrapping_micros(4294967.297), 1u);
}
}
