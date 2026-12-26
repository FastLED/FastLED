// 64-bit integers in JSON on the low-memory tier. Linked against the TINY library,
// so it cannot use the shared host-tier test objects.
#include "FastLED.h"
#include "fl/stl/json.h"
#include "fl/stl/limits.h"
#include "fl/stl/malloc.h"

#if FL_PLATFORM_HAS_LARGE_MEMORY
#error "This test must be compiled for the low-memory tier"
#endif

namespace {
int gFailAt = -1;  // Refuse this allocation and all later ones.
int gCount = 0;
bool allowMalloc(size_t) {
    return gFailAt < 0 || gCount++ < gFailAt;
}

// Every allocation of the parser fails once: the result is the whole document or
// null. Returns the number of allocations, or -1.
int failEveryAllocation() {
    const fl::string document =
        "{\"numbers\":[4294967312,-7,16777217,1,2,3,4,5,6,7,8,9],\"deep\":[[[[{\"end\":[]}]]]],"
        "\"words\":[true,false,null,\"x\",{}],\"escaped\":\"tab\\t, \\u00e9 and enough text to leave "
        "the inline buffer of the string behind, on every tier\","
        "\"a key that is much too long for the inline buffer of fl::string on every tier\":"
        "\"a value that is much too long for the inline buffer of fl::string, too\"}";
    const fl::string expected = fl::json::parse(document).to_string();
    fl::libc_impl::set_malloc_hook(allowMalloc);
    int result = expected == "null" ? -1 : 0;
    bool refused = true;
    for (int index = 0; result >= 0 && refused; ++index) {
        gCount = 0;
        gFailAt = index;
        const fl::json parsed = fl::json::parse(document);
        gFailAt = -1;
        refused = gCount > index;
        const fl::string text = parsed.to_string();
        result = text == "null" || text == expected ? index : -1;
    }
    fl::libc_impl::set_malloc_hook(nullptr);
    return result;
}
} // namespace

// allow-test-main: the TINY ABI cannot link the host-tier shared test objects
int main() {
    struct Case {
        const char* text;
        fl::i64 value;
    };
    const Case cases[] = {
        {"0", 0},
        {"-7", -7},
        {"65536", 65536},
        {"2147483647", 2147483647},
        {"-2147483648", -2147483647LL - 1},
        {"4294967295", 4294967295LL},
        {"4294967296", 4294967296LL},
        {"-4294967312", -4294967312LL},
        {"1700000000000", 1700000000000LL},
        {"10000000000000000", 10000000000000000LL},
        {"9223372036854775807", fl::numeric_limits<fl::i64>::max()},
        {"-9223372036854775808", fl::numeric_limits<fl::i64>::min()},
    };
    int line = 0;
    for (const Case& c : cases) {
        ++line;
        const fl::json number = fl::json::parse(c.text);
        if (number.as_int().value_or(1) != c.value) return line;
        // Parsed, written and read as a string: always the same digits.
        if (number.to_string() != c.text) return 20 + line;
        if (number.as_string().value_or("") != c.text) return 40 + line;
        if (fl::to_string(c.value) != c.text) return 60 + line;
        if (number.as_float().value_or(0.5f) != static_cast<float>(c.value)) return 80 + line;
        if (number.as_double().value_or(0.5) != static_cast<double>(c.value)) return 100 + line;
    }
    if (failEveryAllocation() < 10) return 121;
    fl::string largest;
    largest.append(fl::numeric_limits<fl::u64>::max());
    return largest == "18446744073709551615" ? 0 : 120;
}
