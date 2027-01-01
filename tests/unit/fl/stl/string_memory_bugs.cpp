// fl::string memory-safety tests (StringHolder capacity bugs).
// Extracted from string.cpp (sub-issue of #3131, meta #3127).

#include "fl/stl/compiler_control.h"
#include "fl/stl/cstring.h"
#include "fl/stl/string.h"
#include "fl/stl/detail/string_holder.h"
#include "test.h"
#include "test_malloc_budget.h"

FL_TEST_FILE(FL_FILEPATH) {

using namespace fl;

namespace string_growth_failure_test {
struct FailGrowth {
    bool previous = StringHolder::setGrowFailureForTesting(true);
    ~FailGrowth() { StringHolder::setGrowFailureForTesting(previous); }
};
}

FL_TEST_CASE("String failed heap growth preserves content and terminator") {
    fl::string value(FASTLED_STR_INLINED_SIZE + 20, 'x');
    const fl::size length = value.size();
    const fl::size capacity = value.capacity();
    const char *data = value.c_str();
    {
        string_growth_failure_test::FailGrowth fail;
        FL_CHECK_EQ(value.write('y'), length);
        FL_CHECK_EQ(value.size(), length);
        FL_CHECK_EQ(value.capacity(), capacity);
        FL_CHECK_EQ(value.c_str(), data);
        FL_CHECK_EQ(value.c_str()[length], '\0');
        value.reserve(length + 100);
        FL_CHECK_EQ(value.size(), length);
        FL_CHECK_EQ(value.capacity(), capacity);
        FL_CHECK_EQ(value.c_str()[length], '\0');
        // Also reject self-referential growth without corrupting its source.
        FL_CHECK_EQ(value.write(value.c_str(), value.size()), length);
        FL_CHECK_EQ(value.size(), length);
        FL_CHECK_EQ(value.c_str()[length], '\0');
    }
    value.append('z');
    FL_CHECK_EQ(value.size(), length + 1);
    FL_CHECK_EQ(value[length], 'z');
    FL_CHECK_EQ(value.c_str()[value.size()], '\0');
}

FL_TEST_CASE("String resize materializes short literal and view storage") {
    const auto verify = [](fl::string value) {
        value.resize(5, 'x');
        FL_REQUIRE_EQ(value.size(), 5u);
        FL_CHECK_EQ(value, "abcxx");
        FL_CHECK_EQ(value.c_str()[value.size()], '\0');
    };
    FL_SUBCASE("literal") {
        verify(fl::string::from_literal("abc"));
    }
    FL_SUBCASE("view") {
        verify(fl::string::from_view("abc", 3));
    }
}

FL_TEST_CASE("String resize preserves heap data when growth fails") {
    fl::string value(FASTLED_STR_INLINED_SIZE + 20, 'x');
    const fl::size length = value.size();
    const fl::size capacity = value.capacity();
    const char* originalData = value.c_str();
    {
        string_growth_failure_test::FailGrowth fail;
        value.resize(length + 100, 'y');
        FL_REQUIRE_EQ(value.size(), length);
        FL_CHECK_EQ(value.capacity(), capacity);
        FL_CHECK_EQ(value.c_str(), originalData);
        for (fl::size index = 0; index < length; ++index) {
            FL_CHECK_EQ(value[index], 'x');
        }
        FL_CHECK_EQ(value.c_str()[length], '\0');
    }
    value.resize(length + 1, 'z');
    FL_REQUIRE_EQ(value.size(), length + 1);
    FL_CHECK_EQ(value[length], 'z');
    FL_CHECK_EQ(value.c_str()[value.size()], '\0');
}

//=============================================================================
// SECTION: Tests from string_memory_bugs.cpp
//=============================================================================


FL_TEST_CASE("StringHolder - Capacity off-by-one bugs") {
    // These tests are designed to expose the bugs where mCapacity is set to mLength
    // instead of mLength + 1 in StringHolder constructors

    FL_SUBCASE("StringHolder(fl::size length) capacity bug") {
        // This constructor should allocate length+1 bytes and set mCapacity = length+1
        // But it incorrectly sets mCapacity = mLength (missing the +1 for null terminator)

        // Create a string that will use StringHolder(fl::size length) constructor
        // This happens when we create a string with a specific length
        fl::string s1("x");  // Short string, inline storage

        // Now force it to grow beyond inline storage
        // This will trigger StringHolder allocation
        fl::size target_size = FASTLED_STR_INLINED_SIZE + 10;
        for (fl::size i = 1; i < target_size; ++i) {
            s1.append("x");
        }

        FL_CHECK(s1.size() == target_size);
        FL_CHECK(s1.capacity() >= target_size);  // Should be >= target_size + 1 for null terminator

        // The bug manifests when we try to append more data
        // With incorrect capacity, buffer overruns can occur
        s1.append("y");
        FL_CHECK(s1.size() == target_size + 1);
        FL_CHECK(s1[target_size] == 'y');
        FL_CHECK(s1.c_str()[target_size + 1] == '\0');  // Null terminator should be present
    }

    FL_SUBCASE("StringHolder(const char*, fl::size) capacity bug") {
        // This constructor has the same bug: mCapacity = mLength instead of mLength + 1

        // Create a long string that will trigger heap allocation
        fl::string long_str(FASTLED_STR_INLINED_SIZE + 20, 'a');
        fl::string s(long_str.c_str());

        FL_CHECK(s.size() == long_str.length());

        // Verify capacity is correct (should include null terminator)
        // Bug: capacity will be equal to length, missing +1 for null terminator

        // This might not catch the bug directly, but the next operation will
        FL_CHECK(s.capacity() >= long_str.length());

        // Try to append - this can cause buffer issues with wrong capacity
        s.append("b");
        FL_CHECK(s.size() == long_str.length() + 1);
        FL_CHECK(s[long_str.length()] == 'b');

        // Verify null termination is intact
        FL_CHECK(s.c_str()[s.size()] == '\0');
    }

    FL_SUBCASE("StringHolder::grow() fallback path capacity bug") {
        // In grow(), when realloc fails and malloc is used as fallback,
        // mCapacity = mLength is used instead of mLength + 1

        // We can't easily force realloc to fail, but we can test the normal path
        // and document that line 79 in str.cpp has the same bug

        fl::string s("Start");

        // Grow the string multiple times
        // Note: "_extra_data_to_force_growth" is 27 characters
        for (int i = 0; i < 10; ++i) {
            fl::size old_size = s.size();
            s.append("_extra_data_to_force_growth");
            FL_CHECK(s.size() == old_size + 27);
        }

        // Verify final state
        FL_CHECK(s.size() == 5 + (10 * 27));
        FL_CHECK(s.capacity() >= s.size());
        FL_CHECK(s.c_str()[s.size()] == '\0');
    }

    FL_SUBCASE("Copy with length exactly at inline boundary") {
        // Test strings that are exactly at the boundary between inline and heap storage
        // This is where off-by-one errors are most likely to manifest

        fl::size boundary = FASTLED_STR_INLINED_SIZE - 1;
        fl::string boundary_str(boundary, 'b');

        fl::string s1(boundary_str.c_str());
        FL_CHECK(s1.size() == boundary);

        // This should still fit in inline storage (boundary + 1 for null terminator <= SIZE)
        // Now push it just over the boundary
        s1.append("X");
        FL_CHECK(s1.size() == boundary + 1);

        // At this point, if SIZE = 64 and boundary = 63, then:
        // - boundary + 1 = 64 characters
        // - We need 65 bytes total (64 + 1 for null terminator)
        // - This should trigger heap allocation

        // Verify we can still access and modify the string
        s1.append("Y");
        FL_CHECK(s1.size() == boundary + 2);
        FL_CHECK(s1[boundary] == 'X');
        FL_CHECK(s1[boundary + 1] == 'Y');
    }

    FL_SUBCASE("Null terminator preservation after operations") {
        // Verify that null terminators are always correctly placed

        fl::string s1("Hello");
        FL_CHECK(s1.c_str()[5] == '\0');
        FL_CHECK(fl::strlen(s1.c_str()) == 5);

        s1.append(" World");
        FL_CHECK(s1.c_str()[11] == '\0');
        FL_CHECK(fl::strlen(s1.c_str()) == 11);

        // Force heap allocation
        fl::string long_append(FASTLED_STR_INLINED_SIZE, 'x');
        s1.append(long_append.c_str());
        FL_CHECK(s1.c_str()[s1.size()] == '\0');
        FL_CHECK(fl::strlen(s1.c_str()) == s1.size());
    }

    FL_SUBCASE("Capacity after copy operations") {
        // Test that capacity is correctly maintained during copy-on-write operations

        fl::string long_str(FASTLED_STR_INLINED_SIZE + 50, 'c');
        fl::string s1(long_str.c_str());
        fl::string s2 = s1;  // Copy (copy-on-write)

        // Both should report same size
        FL_CHECK(s1.size() == s2.size());
        FL_CHECK(s1.size() == long_str.length());

        // Modify s2 to trigger copy-on-write
        s2.append("_modified");

        // s1 should be unchanged
        FL_CHECK(s1.size() == long_str.length());

        // s2 should have grown
        FL_CHECK(s2.size() == long_str.length() + 9);

        // Both should maintain proper null termination
        FL_CHECK(s1.c_str()[s1.size()] == '\0');
        FL_CHECK(s2.c_str()[s2.size()] == '\0');
        FL_CHECK(fl::strlen(s1.c_str()) == s1.size());
        FL_CHECK(fl::strlen(s2.c_str()) == s2.size());
    }
}

FL_TEST_CASE("StringHolder - hasCapacity checks") {
    // Test the hasCapacity() method which relies on mCapacity being correct

    FL_SUBCASE("Reserve and capacity tracking") {
        fl::string s;

        // Start with empty string
        FL_CHECK(s.empty());

        // Reserve space
        s.reserve(100);
        FL_CHECK(s.capacity() >= 100);

        // Add content up to reserved capacity
        for (fl::size i = 0; i < 50; ++i) {
            s.append("a");
        }
        FL_CHECK(s.size() == 50);

        // Capacity should accommodate null terminator
        // If capacity was set to size (bug), then we'd have buffer issues
        FL_CHECK(s.capacity() >= 50);

        // Continue appending
        for (fl::size i = 0; i < 50; ++i) {
            s.append("b");
        }
        FL_CHECK(s.size() == 100);

        // Verify null termination
        FL_CHECK(s.c_str()[100] == '\0');
        FL_CHECK(fl::strlen(s.c_str()) == 100);
    }

    FL_SUBCASE("Write operations and capacity") {
        fl::string s;

        // Use write() method which checks capacity
        const char* data1 = "First chunk of data";
        s.write(data1, fl::strlen(data1));
        FL_CHECK(s.size() == fl::strlen(data1));
        FL_CHECK(fl::strcmp(s.c_str(), data1) == 0);

        // Write more data
        const char* data2 = " and second chunk";
        s.write(data2, fl::strlen(data2));

        fl::size expected_size = fl::strlen(data1) + fl::strlen(data2);
        FL_CHECK(s.size() == expected_size);
        FL_CHECK(s.c_str()[expected_size] == '\0');

        // Force heap allocation by writing a large amount
        fl::size large_size = FASTLED_STR_INLINED_SIZE + 100;
        for (fl::size i = s.size(); i < large_size; ++i) {
            s.write('x');
        }

        FL_CHECK(s.size() == large_size);
        FL_CHECK(s.c_str()[large_size] == '\0');
    }
}

FL_TEST_CASE("StringHolder - Edge cases exposing capacity bugs") {
    FL_SUBCASE("Exact boundary conditions") {
        // Test strings of length 0, 1, SIZE-1, SIZE, SIZE+1

        // Length 0
        fl::string s0;
        FL_CHECK(s0.size() == 0);
        FL_CHECK(s0.c_str()[0] == '\0');

        // Length 1
        fl::string s1("a");
        FL_CHECK(s1.size() == 1);
        FL_CHECK(s1.c_str()[1] == '\0');
        FL_CHECK(fl::strlen(s1.c_str()) == 1);

        // Length SIZE-1 (should fit inline with null terminator)
        fl::string str_size_minus_1(FASTLED_STR_INLINED_SIZE - 1, 'm');
        fl::string s_sm1(str_size_minus_1.c_str());
        FL_CHECK(s_sm1.size() == FASTLED_STR_INLINED_SIZE - 1);
        FL_CHECK(s_sm1.c_str()[FASTLED_STR_INLINED_SIZE - 1] == '\0');

        // Length SIZE (exactly at boundary, needs heap)
        fl::string str_size(FASTLED_STR_INLINED_SIZE, 's');
        fl::string s_s(str_size.c_str());
        FL_CHECK(s_s.size() == FASTLED_STR_INLINED_SIZE);
        FL_CHECK(s_s.c_str()[FASTLED_STR_INLINED_SIZE] == '\0');
        FL_CHECK(fl::strlen(s_s.c_str()) == FASTLED_STR_INLINED_SIZE);

        // Length SIZE+1
        fl::string str_size_plus_1(FASTLED_STR_INLINED_SIZE + 1, 'p');
        fl::string s_sp1(str_size_plus_1.c_str());
        FL_CHECK(s_sp1.size() == FASTLED_STR_INLINED_SIZE + 1);
        FL_CHECK(s_sp1.c_str()[FASTLED_STR_INLINED_SIZE + 1] == '\0');
        FL_CHECK(fl::strlen(s_sp1.c_str()) == FASTLED_STR_INLINED_SIZE + 1);
    }

    FL_SUBCASE("Multiple append operations at boundaries") {
        fl::string s;

        // Build up to exactly SIZE-1
        for (fl::size i = 0; i < FASTLED_STR_INLINED_SIZE - 1; ++i) {
            s.append("a");
        }
        FL_CHECK(s.size() == FASTLED_STR_INLINED_SIZE - 1);

        // One more append pushes to exactly SIZE
        s.append("b");
        FL_CHECK(s.size() == FASTLED_STR_INLINED_SIZE);
        FL_CHECK(s.c_str()[FASTLED_STR_INLINED_SIZE] == '\0');

        // One more append forces heap allocation
        s.append("c");
        FL_CHECK(s.size() == FASTLED_STR_INLINED_SIZE + 1);
        FL_CHECK(s.c_str()[FASTLED_STR_INLINED_SIZE + 1] == '\0');

        // Verify content is correct
        FL_CHECK(s[FASTLED_STR_INLINED_SIZE - 1] == 'b');
        FL_CHECK(s[FASTLED_STR_INLINED_SIZE] == 'c');
    }

    FL_SUBCASE("Substr operations preserving null termination") {
        fl::string original("This is a test string for substring operations");

        fl::string sub1 = original.substr(0, 4);  // "This"
        FL_CHECK(sub1.size() == 4);
        FL_CHECK(sub1.c_str()[4] == '\0');
        FL_CHECK(fl::strcmp(sub1.c_str(), "This") == 0);

        fl::string sub2 = original.substr(10, 4);  // "test"
        FL_CHECK(sub2.size() == 4);
        FL_CHECK(sub2.c_str()[4] == '\0');
        FL_CHECK(fl::strcmp(sub2.c_str(), "test") == 0);

        fl::string sub3 = original.substr(original.size() - 10);  // "operations"
        FL_CHECK(sub3.size() == 10);
        FL_CHECK(sub3.c_str()[10] == '\0');
        FL_CHECK(fl::strcmp(sub3.c_str(), "operations") == 0);
    }
}

FL_TEST_CASE("StringHolder - Memory safety with incorrect capacity") {
    // These tests attempt to expose memory corruption that would occur
    // if capacity is set incorrectly (missing +1 for null terminator)

    FL_SUBCASE("Rapid growth and access patterns") {
        fl::string s("initial");

        // Grow in various increments
        s.append("_1234567890");
        FL_CHECK(fl::strlen(s.c_str()) == s.size());

        s.append("_abcdefghijklmnopqrstuvwxyz");
        FL_CHECK(fl::strlen(s.c_str()) == s.size());

        // Force transition from inline to heap multiple times
        s.clear();
        s = "short";
        FL_CHECK(fl::strlen(s.c_str()) == 5);

        fl::string long_data(FASTLED_STR_INLINED_SIZE * 2, 'L');
        s = long_data.c_str();
        FL_CHECK(fl::strlen(s.c_str()) == long_data.length());

        s.clear();
        s = "tiny";
        FL_CHECK(fl::strlen(s.c_str()) == 4);
    }

    FL_SUBCASE("Copy and modify patterns") {
        fl::string base(FASTLED_STR_INLINED_SIZE + 10, 'B');
        fl::string s1(base.c_str());

        // Create multiple copies
        fl::string s2 = s1;
        fl::string s3 = s1;
        fl::string s4 = s1;

        // Modify each copy differently
        s2.append("_s2");
        s3.append("_s3");
        s4.append("_s4");

        // All should maintain null termination
        FL_CHECK(fl::strlen(s1.c_str()) == s1.size());
        FL_CHECK(fl::strlen(s2.c_str()) == s2.size());
        FL_CHECK(fl::strlen(s3.c_str()) == s3.size());
        FL_CHECK(fl::strlen(s4.c_str()) == s4.size());

        // Original should be unchanged
        FL_CHECK(s1.size() == base.length());

        // Copies should have grown
        FL_CHECK(s2.size() == base.length() + 3);
        FL_CHECK(s3.size() == base.length() + 3);
        FL_CHECK(s4.size() == base.length() + 3);
    }

    FL_SUBCASE("Insert operations with capacity constraints") {
        fl::string s("Hello World");

        // Insert in the middle
        s.insert(5, " Beautiful");
        FL_CHECK(fl::strlen(s.c_str()) == s.size());
        FL_CHECK(fl::strcmp(s.c_str(), "Hello Beautiful World") == 0);

        // Insert at the beginning
        s.insert(0, ">> ");
        FL_CHECK(fl::strlen(s.c_str()) == s.size());

        // Insert at the end
        s.insert(s.size(), " <<");
        FL_CHECK(fl::strlen(s.c_str()) == s.size());

        // Verify null termination throughout
        FL_CHECK(s.c_str()[s.size()] == '\0');
    }
}



FL_TEST_CASE("fl::string keeps its contents when heap growth is refused #5941") {
    const fl::string chunk(
        "0123456789012345678901234567890123456789012345678901234567890123456789");
    fl::string inlined("short");
    fl::string heap = chunk;
    fl::string shared = heap;  // forces copy-on-write
    {
        fl_test::MallocBudget deny;
        inlined.append(chunk.c_str());  // inline to heap
        shared.append(chunk.c_str());   // copy-on-write
        heap.reserve(4096);
    }
    FL_CHECK_EQ(inlined, "short");
    FL_CHECK_EQ(shared, chunk);
    FL_CHECK_EQ(heap, chunk);
    inlined.append(chunk.c_str());
    FL_CHECK_EQ(inlined.size(), 5u + chunk.size());
}

FL_TEST_CASE("fl::string discards writes it cannot detach for #5941") {
    fl::string original;
    for (int i = 0; i < 10; ++i) original += "abcdefghij";
    const fl::string expected(original.c_str(), original.size());
    fl::string copy = original;
    const char view[80] = "0123456789012345678901234567890123456789012345678901234567890123456789";
    fl::string borrowed = fl::string::from_view(view, 66);  // not terminated at 66
    {
        fl_test::MallocBudget deny;
        copy[0] = 'y';
        copy.at(1) = 'y';
        copy.pop_back();
        copy.resize(5);
        for (char &c : copy) c = 'z';
        FL_CHECK(copy.begin() == copy.end());
        FL_CHECK_EQ(copy, original);
        // A borrowed view that cannot be terminated becomes empty.
        FL_CHECK_EQ(borrowed.c_str()[0], '\0');
        FL_CHECK_EQ(borrowed.size(), 0u);
    }
    FL_CHECK_EQ(original, expected);
    FL_CHECK_EQ(copy, expected);
    copy[0] = 'y';
    FL_CHECK_EQ(copy[0], 'y');
    FL_CHECK_EQ(original, expected);
}

FL_TEST_CASE("fl::string assign accepts its own characters and survives refusal #5941") {
    fl::string text;
    for (int i = 0; i < 10; ++i) text += "0123456789";
    const fl::string expected(text.c_str() + 1, 99);
    text.assign(text.c_str() + 1, 99);
    FL_CHECK_EQ(text, expected);

    // A short range of the string's own heap buffer.
    fl::string prefix(expected.c_str(), 99);
    prefix.assign(prefix.begin(), prefix.begin() + 3);
    FL_CHECK_EQ(prefix, "123");

    const fl::string longer(expected.c_str(), 99);
    fl::string kept("kept");
    fl::string shared = longer;  // mutable begin() must detach, and cannot
    {
        fl_test::MallocBudget deny;
        kept.assign(longer.begin(), longer.end());
        FL_CHECK_EQ(kept, "kept");
        kept.assign(shared.begin(), shared.end());
    }
    FL_CHECK_EQ(kept, "kept");
    kept.assign(longer.begin(), longer.end());
    FL_CHECK_EQ(kept, longer);
}

FL_TEST_CASE("fl::string survives refused copies, inserts and swaps #5941") {
    fl::string text;
    for (int i = 0; i < 20; ++i) text += "0123456789";
    const fl::string medium(text.c_str(), 70);

    // A longer copy into a uniquely owned heap buffer reallocates.
    fl::string grown(medium.c_str());
    grown.assign(text.c_str(), text.size());
    FL_CHECK_EQ(grown, text);

    fl::string assigned(medium.c_str());
    fl::string shared = assigned;
    fl::string literal = fl::string::from_literal(
        "a literal that is longer than the sixty-four byte inline buffer of fl::string");
    const fl::string literalText = literal.c_str();
    {
        fl_test::MallocBudget deny;
        assigned.assign(text.c_str(), text.size());
        assigned.assign(100, 'x');
        shared.insert(0, 100, 'x');
        shared.erase(0, 1);
        shared.replace(0, 1, text.c_str());
        shared.shrink_to_fit();
        literal.insert(0, "x");
        literal.erase(0, 1);
    }
    FL_CHECK_EQ(assigned, medium);
    FL_CHECK_EQ(shared, medium);
    FL_CHECK_EQ(literal, literalText);
    {
        fl_test::MallocBudget deny;
        shared.clear();  // clearing a shared buffer needs no allocation
    }
    FL_CHECK_TRUE(shared.empty());
    FL_CHECK_EQ(assigned, medium);
}

} // FL_TEST_FILE
