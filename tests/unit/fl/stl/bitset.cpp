#include "fl/stl/bitset.h"
#include "fl/stl/new.h"
#include "test.h"
#include "fl/stl/move.h"
#include "fl/stl/int.h"
#include "fl/stl/malloc.h"

FL_TEST_FILE(FL_FILEPATH) {

using namespace fl;

// Test the utility functions
FL_TEST_CASE("fl::popcount") {
    FL_CHECK_EQ(popcount(0u), 0);
    FL_CHECK_EQ(popcount(1u), 1);
    FL_CHECK_EQ(popcount(3u), 2);
    FL_CHECK_EQ(popcount(7u), 3);
    FL_CHECK_EQ(popcount(15u), 4);
    FL_CHECK_EQ(popcount(255u), 8);
    // High-word bits must count. (The AVR truncation these pin, a 16-bit
    // `unsigned int` popcount, only reproduces on 16-bit-int targets.)
    FL_CHECK_EQ(popcount(fl::u32(0x011fffffu)), 22);
    FL_CHECK_EQ(popcount(fl::u32(0xffffffffu)), 32);
    FL_CHECK_EQ(popcount(fl::u64(0xffffffff00000001ull)), 33);
    // Negative signed values count only their own width.
    FL_CHECK_EQ(popcount(fl::i8(-1)), 8);
    FL_CHECK_EQ(popcount(fl::i16(-1)), 16);
}

FL_TEST_CASE("fl::countr_zero") {
    FL_CHECK_EQ(countr_zero(1u), 0);
    FL_CHECK_EQ(countr_zero(2u), 1);
    FL_CHECK_EQ(countr_zero(4u), 2);
    FL_CHECK_EQ(countr_zero(8u), 3);
    FL_CHECK_EQ(countr_zero(16u), 4);
    FL_CHECK_EQ(countr_zero(fl::u32(0x00010000u)), 16);
    FL_CHECK_EQ(countr_zero(fl::u64(0x0000000100000000ull)), 32);
}

// Test bitset_fixed class
FL_TEST_CASE("fl::bitset_fixed<8> - basic operations") {
    bitset_fixed<8> bs;

    FL_SUBCASE("construction and size") {
        FL_CHECK_EQ(bs.size(), 8);
        FL_CHECK(bs.none());
        FL_CHECK(!bs.any());
    }

    FL_SUBCASE("set and test") {
        bs.set(0);
        FL_CHECK(bs.test(0));
        FL_CHECK(!bs.test(1));
        FL_CHECK(bs.any());
        FL_CHECK_EQ(bs.count(), 1);

        bs.set(7);
        FL_CHECK(bs.test(7));
        FL_CHECK_EQ(bs.count(), 2);
    }

    FL_SUBCASE("reset") {
        bs.set(0).set(3).set(7);
        FL_CHECK_EQ(bs.count(), 3);

        bs.reset(3);
        FL_CHECK(!bs.test(3));
        FL_CHECK_EQ(bs.count(), 2);

        bs.reset();
        FL_CHECK(bs.none());
    }

    FL_SUBCASE("flip") {
        bs.flip(2);
        FL_CHECK(bs.test(2));
        bs.flip(2);
        FL_CHECK(!bs.test(2));

        bs.set(0).set(4);
        bs.flip();
        FL_CHECK(!bs.test(0));
        FL_CHECK(!bs.test(4));
        FL_CHECK(bs.test(1));
        FL_CHECK_EQ(bs.count(), 6);
    }
}

FL_TEST_CASE("fl::bitset_fixed<8> - count, any, none") {
    bitset_fixed<8> bs;

    FL_CHECK_EQ(bs.count(), 0);
    FL_CHECK(bs.none());
    FL_CHECK(!bs.any());

    bs.set(1).set(3).set(5);
    FL_CHECK_EQ(bs.count(), 3);
    FL_CHECK(bs.any());
    FL_CHECK(!bs.none());
}

FL_TEST_CASE("fl::bitset_fixed<8> - bitwise operators") {
    bitset_fixed<8> bs1;
    bitset_fixed<8> bs2;

    bs1.set(0).set(2).set(4);
    bs2.set(1).set(2).set(3);

    FL_SUBCASE("AND") {
        auto result = bs1 & bs2;
        FL_CHECK(result.test(2));
        FL_CHECK(!result.test(0));
        FL_CHECK(!result.test(1));
        FL_CHECK_EQ(result.count(), 1);
    }

    FL_SUBCASE("OR") {
        auto result = bs1 | bs2;
        FL_CHECK(result.test(0));
        FL_CHECK(result.test(1));
        FL_CHECK(result.test(2));
        FL_CHECK(result.test(3));
        FL_CHECK(result.test(4));
        FL_CHECK_EQ(result.count(), 5);
    }

    FL_SUBCASE("XOR") {
        auto result = bs1 ^ bs2;
        FL_CHECK(result.test(0));
        FL_CHECK(result.test(1));
        FL_CHECK(!result.test(2));
        FL_CHECK(result.test(3));
        FL_CHECK(result.test(4));
        FL_CHECK_EQ(result.count(), 4);
    }

    FL_SUBCASE("NOT") {
        auto result = ~bs1;
        FL_CHECK(!result.test(0));
        FL_CHECK(result.test(1));
        FL_CHECK(!result.test(2));
        FL_CHECK_EQ(result.count(), 5);
    }
}

FL_TEST_CASE("fl::bitset_fixed<16> - larger size") {
    bitset_fixed<16> bs;
    FL_CHECK_EQ(bs.size(), 16);

    for (u32 i = 0; i < 16; ++i) {
        bs.set(i);
    }
    FL_CHECK_EQ(bs.count(), 16);
    FL_CHECK(bs.any());
}

FL_TEST_CASE("fl::bitset_fixed<32> - cross-block operations") {
    bitset_fixed<32> bs;

    bs.set(0);   // First block
    bs.set(15);  // End of first block
    bs.set(16);  // Second block
    bs.set(31);  // End of second block

    FL_CHECK(bs.test(0));
    FL_CHECK(bs.test(15));
    FL_CHECK(bs.test(16));
    FL_CHECK(bs.test(31));
    FL_CHECK_EQ(bs.count(), 4);
}

FL_TEST_CASE("fl::bitset_fixed<8> - assign") {
    bitset_fixed<8> bs;

    bs.assign(5, true);
    FL_CHECK(bs.test(0));
    FL_CHECK(bs.test(4));
    FL_CHECK(!bs.test(5));
    FL_CHECK_EQ(bs.count(), 5);

    bs.assign(3, false);
    FL_CHECK(!bs.test(0));
    FL_CHECK(!bs.test(2));
    FL_CHECK(bs.test(4));  // Beyond assigned range
}

FL_TEST_CASE("fl::bitset_fixed<16> - find_first") {
    bitset_fixed<16> bs;

    bs.set(5);
    FL_CHECK_EQ(bs.find_first(true), 5);

    bs.set(3);
    FL_CHECK_EQ(bs.find_first(true), 3);

    FL_CHECK_EQ(bs.find_first(true, 4), 5);
    FL_CHECK_EQ(bs.find_first(true, 6), -1);
}

FL_TEST_CASE("fl::bitset_fixed<16> - find_run") {
    bitset_fixed<16> bs;

    bs.set(3).set(4).set(5).set(6);
    FL_CHECK_EQ(bs.find_run(true, 3), 3);
    FL_CHECK_EQ(bs.find_run(true, 4), 3);
    FL_CHECK_EQ(bs.find_run(true, 5), -1);
}

// Test bitset_inlined class
FL_TEST_CASE("fl::bitset_inlined<16> - basic operations") {
    bitset_inlined<16> bs;
    FL_CHECK_EQ(bs.size(), 16);
    FL_CHECK(bs.none());

    bs.set(5);
    FL_CHECK(bs.test(5));
    FL_CHECK_EQ(bs.count(), 1);
}

FL_TEST_CASE("fl::bitset_inlined<16> - dynamic growth") {
    bitset_inlined<16> bs;

    bs.set(20);  // Forces dynamic allocation
    FL_CHECK(bs.test(20));
    FL_CHECK(bs.size() > 16);
}

FL_TEST_CASE("fl::bitset_inlined<16> - preserve on growth") {
    bitset_inlined<16> bs;
    bs.set(5).set(10);
    bs.set(25);  // Triggers growth
    FL_CHECK(bs.test(5));
    FL_CHECK(bs.test(10));
    FL_CHECK(bs.test(25));
    FL_CHECK_EQ(bs.count(), 3);
}

FL_TEST_CASE("fl::bitset_inlined<16> - resize") {
    bitset_inlined<16> bs;

    bs.set(5);
    bs.resize(32);
    FL_CHECK(bs.test(5));
    FL_CHECK(bs.size() >= 32);
}

FL_TEST_CASE("fl::bitset_inlined<16> - copy and move") {
    bitset_inlined<16> bs;
    bs.set(5).set(10);

    bitset_inlined<16> bs2(bs);
    FL_CHECK(bs2.test(5));
    FL_CHECK(bs2.test(10));
    FL_CHECK_EQ(bs2.count(), 2);
}

FL_TEST_CASE("fl::bitset_inlined<16> - bitwise operators") {
    bitset_inlined<16> bs1;
    bitset_inlined<16> bs2;

    bs1.set(2).set(5).set(8);
    bs2.set(5).set(8).set(11);

    auto result_and = bs1 & bs2;
    FL_CHECK(result_and.test(5));
    FL_CHECK(result_and.test(8));
    FL_CHECK_EQ(result_and.count(), 2);

    auto result_or = bs1 | bs2;
    FL_CHECK(result_or.test(2));
    FL_CHECK(result_or.test(5));
    FL_CHECK(result_or.test(11));
    FL_CHECK_EQ(result_or.count(), 4);
}

FL_TEST_CASE("fl::bitset_inlined<16> - find_first") {
    bitset_inlined<16> bs;

    bs.set(5).set(10);
    FL_CHECK_EQ(bs.find_first(true), 5);
    FL_CHECK_EQ(bs.find_first(true, 6), 10);
}

FL_TEST_CASE("fl::bitset - type alias") {
    bitset<> bs;
    FL_CHECK_EQ(bs.size(), 16);

    bitset<32> bs32;
    FL_CHECK_EQ(bs32.size(), 32);
}

FL_TEST_CASE("fl::bitset_fixed - type alias") {
    bitset_fixed<8> bs;
    FL_CHECK_EQ(bs.size(), 8);

    bitset_fixed<64> bs64;
    FL_CHECK_EQ(bs64.size(), 64);
}

FL_TEST_CASE("fl::bitset_fixed<8> - comparison operators") {
    bitset_fixed<8> bs1;
    bitset_fixed<8> bs2;
    bitset_fixed<8> bs3;

    bs1.set(0).set(2);
    bs2.set(0).set(2);
    bs3.set(0).set(2).set(4);

    FL_SUBCASE("operator== equality") {
        FL_CHECK(bs1 == bs2);
        FL_CHECK_FALSE(bs1 == bs3);
    }

    FL_SUBCASE("operator!= inequality") {
        FL_CHECK(bs1 != bs3);
        FL_CHECK_FALSE(bs1 != bs2);
    }

    FL_SUBCASE("operator< less than") {
        FL_CHECK(bs1 < bs3);
        FL_CHECK_FALSE(bs3 < bs1);
        FL_CHECK_FALSE(bs1 < bs2);
    }

    FL_SUBCASE("operator<= less than or equal") {
        FL_CHECK(bs1 <= bs2);
        FL_CHECK(bs1 <= bs3);
        FL_CHECK_FALSE(bs3 <= bs1);
    }

    FL_SUBCASE("operator> greater than") {
        FL_CHECK(bs3 > bs1);
        FL_CHECK_FALSE(bs1 > bs3);
        FL_CHECK_FALSE(bs1 > bs2);
    }

    FL_SUBCASE("operator>= greater than or equal") {
        FL_CHECK(bs2 >= bs1);
        FL_CHECK(bs3 >= bs1);
        FL_CHECK_FALSE(bs1 >= bs3);
    }
}

FL_TEST_CASE("fl::bitset_inlined<16> - comparison operators") {
    bitset_inlined<16> bs1;
    bitset_inlined<16> bs2;
    bitset_inlined<16> bs3;

    bs1.set(3).set(7);
    bs2.set(3).set(7);
    bs3.set(3).set(7).set(10);

    FL_SUBCASE("operator== equality") {
        FL_CHECK(bs1 == bs2);
        FL_CHECK_FALSE(bs1 == bs3);
    }

    FL_SUBCASE("operator!= inequality") {
        FL_CHECK(bs1 != bs3);
        FL_CHECK_FALSE(bs1 != bs2);
    }

    FL_SUBCASE("operator< less than") {
        FL_CHECK(bs1 < bs3);
        FL_CHECK_FALSE(bs3 < bs1);
        FL_CHECK_FALSE(bs1 < bs2);
    }

    FL_SUBCASE("operator<= less than or equal") {
        FL_CHECK(bs1 <= bs2);
        FL_CHECK(bs1 <= bs3);
        FL_CHECK_FALSE(bs3 <= bs1);
    }

    FL_SUBCASE("operator> greater than") {
        FL_CHECK(bs3 > bs1);
        FL_CHECK_FALSE(bs1 > bs3);
        FL_CHECK_FALSE(bs1 > bs2);
    }

    FL_SUBCASE("operator>= greater than or equal") {
        FL_CHECK(bs2 >= bs1);
        FL_CHECK(bs3 >= bs1);
        FL_CHECK_FALSE(bs1 >= bs3);
    }
}

namespace {
bool refuseBitsetMalloc(size_t) FL_NO_EXCEPT { return false; }

// Every allocation fails while this object lives.
struct OutOfMemory {
    OutOfMemory() FL_NO_EXCEPT { fl::libc_impl::set_malloc_hook(refuseBitsetMalloc); }
    ~OutOfMemory() FL_NO_EXCEPT { fl::libc_impl::set_malloc_hook(nullptr); }
};
} // namespace

FL_TEST_CASE("bitset_dynamic that cannot grow keeps its bits #5881") {
    bitset_dynamic bs(20);
    bs.set(3);
    bs.set(19);
    {
        OutOfMemory oom;
        FL_CHECK_FALSE(bs.resize(100));
        FL_CHECK_EQ(bs.size(), 20u);
        bs.set(99);
        bs.flip(99);
        bs.push_back();  // still fits into the second block
        FL_CHECK_EQ(bs.size(), 21u);
        bs.assign(100, true);
        FL_CHECK_EQ(bs.size(), 21u);
        FL_CHECK_EQ(bs.count(), 21u);
        FL_CHECK_FALSE(bs.test(99));
        FL_CHECK_EQ(bs.find_first(true, 99), -1);
        FL_CHECK(bs.resize(4));  // getting smaller always works
        FL_CHECK_EQ(bs.count(), 4u);
        FL_CHECK(bs.all());
    }
    FL_CHECK(bs.resize(100));
    FL_CHECK_EQ(bs.count(), 4u);  // the new bits are 0
}

FL_TEST_CASE("bitset_dynamic copies are empty when memory runs out #5881") {
    bitset_dynamic big(100);
    big.set(99);
    bitset_dynamic small(8);
    small.set(1);
    OutOfMemory oom;
    bitset_dynamic sized(100);
    FL_CHECK_EQ(sized.size(), 0u);
    bitset_dynamic copy(big);
    FL_CHECK_EQ(copy.size(), 0u);
    FL_CHECK_FALSE(copy.test(99));
    FL_CHECK_EQ((big & big).size(), 0u);
    FL_CHECK_EQ((big | big).size(), 0u);
    FL_CHECK_EQ((big ^ big).size(), 0u);
    FL_CHECK_EQ((~big).size(), 0u);
    big = small;  // fits into the old blocks
    FL_CHECK_EQ(big.size(), 8u);
    FL_CHECK_EQ(big.count(), 1u);
    bitset_dynamic other(fl::move(big));
    big = other;  // needs new blocks
    FL_CHECK_EQ(big.size(), 0u);
}

FL_TEST_CASE("bitset_dynamic refuses a size whose block count would wrap #5881") {
    bitset_dynamic bs(20);
    bs.set(19);
    OutOfMemory oom;
    FL_CHECK_FALSE(bs.resize(0xffffffffu));
    FL_CHECK_EQ(bs.size(), 20u);
    FL_CHECK(bs.test(19));
}

FL_TEST_CASE("inlined bitset that cannot grow keeps its inline bits #5881") {
    fl::bitset<16> bs;
    bs.set(3);
    {
        OutOfMemory oom;
        FL_CHECK_FALSE(bs.resize(100));
        bs.set(99);
        FL_CHECK_EQ(bs.size(), 16u);
        FL_CHECK(bs.test(3));
        FL_CHECK_FALSE(bs.test(99));
        bs.assign(100, true);
        FL_CHECK_EQ(bs.count(), 16u);
        fl::bitset<16> sized(100);
        FL_CHECK_EQ(sized.size(), 16u);
        sized.set(5);
        FL_CHECK(sized.test(5));
    }
    FL_CHECK(bs.resize(100));
    FL_CHECK_EQ(bs.size(), 100u);
    FL_CHECK_EQ(bs.count(), 16u);
}

} // FL_TEST_FILE
