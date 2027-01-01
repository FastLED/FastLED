// test.cpp
// g++ --std=c++11 test.cpp -o test && ./test

#include "fl/stl/malloc.h"
#include "fl/stl/set.h"

#include "fl/stl/unordered_map.h"
#include "fl/stl/cstddef.h"
#include "fl/stl/new.h"
#include "fl/stl/map.h"
#include "fl/stl/memory_resource.h"
#include "fl/stl/vector.h"
#include "test.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/hash.h"
#include "fl/stl/allocator.h"
#include "fl/stl/move.h"
#include "fl/stl/pair.h"
#include "fl/stl/string.h"
#include "fl/stl/vector.h"
#include "initializer_list"
#include "fl/stl/int.h"

FL_TEST_FILE(FL_FILEPATH) {

using namespace fl;

FL_TEST_CASE("Empty map properties") {
    fl::unordered_map<int, int> m;
    FL_REQUIRE_EQ(m.size(), 0u);
    FL_REQUIRE(!m.find_value(42));
    // begin()==end() on empty
    FL_REQUIRE(m.begin() == m.end());
}

FL_TEST_CASE("Single insert, lookup & operator[]") {
    fl::unordered_map<int, int> m;
    m.insert(10, 20);
    FL_REQUIRE_EQ(m.size(), 1u);
    auto *v = m.find_value(10);
    FL_REQUIRE(v);
    FL_REQUIRE_EQ(*v, 20);

    // operator[] default-construct & assignment
    fl::unordered_map<int, fl::string> ms;
    auto &ref = ms[5];
    FL_REQUIRE(ref.empty()); // default-constructed
    FL_REQUIRE_EQ(ms.size(), 1u);
    ref = "hello";
    FL_REQUIRE_EQ(*ms.find_value(5), "hello");

    // operator[] overwrite existing
    ms[5] = "world";
    FL_REQUIRE_EQ(ms.size(), 1u);
    FL_REQUIRE_EQ(*ms.find_value(5), "world");
}

FL_TEST_CASE("Insert duplicate key overwrites without growing") {
    fl::unordered_map<int, fl::string> m;
    m.insert(1, "foo");
    FL_REQUIRE_EQ(m.size(), 1u);
    FL_REQUIRE_EQ(*m.find_value(1), "foo");

    m.insert(1, "bar");
    FL_REQUIRE_EQ(m.size(), 1u);
    FL_REQUIRE_EQ(*m.find_value(1), "bar");
}

FL_TEST_CASE("Multiple distinct inserts & lookups") {
    fl::unordered_map<char, int> m;
    int count = 0;
    for (char c = 'a'; c < 'a' + 10; ++c) {
        FL_MESSAGE("insert " << count++);
        m.insert(c, c - 'a');
    }
    FL_REQUIRE_EQ(m.size(), 10u);
    for (char c = 'a'; c < 'a' + 10; ++c) {
        auto *v = m.find_value(c);
        FL_REQUIRE(v);
        FL_REQUIRE_EQ(*v, static_cast<int>(c - 'a'));
    }
    FL_REQUIRE(!m.find_value('z'));
}

FL_TEST_CASE("Erase and remove behavior") {
    fl::unordered_map<int, int> m;
    m.insert(5, 55);
    m.insert(6, 66);
    FL_REQUIRE_EQ(m.size(), 2u);

    // erase existing
    FL_REQUIRE(m.erase(5));
    FL_REQUIRE_EQ(m.size(), 1u);
    FL_REQUIRE(!m.find_value(5));

    // erase non-existent
    FL_REQUIRE(!m.erase(5));
    FL_REQUIRE_EQ(m.size(), 1u);

    FL_REQUIRE(m.erase(6));
    FL_REQUIRE_EQ(m.size(), 0u);
}

FL_TEST_CASE("Re-insert after erase reuses slot") {
    fl::unordered_map<int, int> m(4);
    m.insert(1, 10);
    FL_REQUIRE(m.erase(1));
    FL_REQUIRE(!m.find_value(1));
    FL_REQUIRE_EQ(m.size(), 0u);

    m.insert(1, 20);
    FL_REQUIRE(m.find_value(1));
    FL_REQUIRE_EQ(*m.find_value(1), 20);
    FL_REQUIRE_EQ(m.size(), 1u);
}

FL_TEST_CASE("Clear resets map and allows fresh inserts") {
    fl::unordered_map<int, int> m(4);
    for (int i = 0; i < 3; ++i)
        m.insert(i, i);
    m.remove(1);
    FL_REQUIRE_EQ(m.size(), 2u);

    m.clear();
    FL_REQUIRE_EQ(m.size(), 0u);
    FL_REQUIRE(!m.find_value(0));
    FL_REQUIRE(!m.find_value(1));
    FL_REQUIRE(!m.find_value(2));

    m.insert(5, 50);
    FL_REQUIRE_EQ(m.size(), 1u);
    FL_REQUIRE_EQ(*m.find_value(5), 50);
}

FL_TEST_CASE("Stress collisions & rehash with small initial capacity") {
    fl::unordered_map<int, int> m(1 /*capacity*/);
    const int N = 100;
    for (int i = 0; i < N; ++i) {
        m.insert(i, i * 3);
        // test that size is increasing
        FL_REQUIRE_EQ(m.size(), static_cast<fl::size_t>(i + 1));
    }
    FL_REQUIRE_EQ(m.size(), static_cast<fl::size_t>(N));
    for (int i = 0; i < N; ++i) {
        auto *v = m.find_value(i);
        FL_REQUIRE(v);
        FL_REQUIRE_EQ(*v, i * 3);
    }
}

FL_TEST_CASE("Iterator round-trip and const-iteration") {
    fl::unordered_map<int, int> m;
    for (int i = 0; i < 20; ++i) {
        m.insert(i, i + 100);
    }

    // non-const iteration
    fl::size_t count = 0;
    for (auto kv : m) {
        FL_REQUIRE_EQ(kv.second, kv.first + 100);
        ++count;
    }
    FL_REQUIRE_EQ(count, m.size());

    // const iteration
    const auto &cm = m;
    count = 0;
    for (auto it = cm.begin(); it != cm.end(); ++it) {
        auto kv = *it;
        FL_REQUIRE_EQ(kv.second, kv.first + 100);
        ++count;
    }
    FL_REQUIRE_EQ(count, cm.size());
}

FL_TEST_CASE("Remove non-existent returns false, find on const map") {
    fl::unordered_map<int, int> m;
    FL_REQUIRE(!m.remove(999));

    const fl::unordered_map<int, int> cm;
    FL_REQUIRE(!cm.find_value(0));
}

FL_TEST_CASE("Inserting multiple elements while deleting them will trigger inline "
          "rehash") {
    const static int MAX_CAPACITY = 2;
    fl::unordered_map<int, int> m(8 /*capacity*/);
    FL_REQUIRE_EQ(8, m.capacity());
    for (int i = 0; i < 8; ++i) {
        m.insert(i, i);
        if (m.size() > MAX_CAPACITY) {
            m.remove(i);
        }
    }
    size_t new_capacity = m.capacity();
    // should still be 8
    FL_REQUIRE_EQ(new_capacity, 8u);
    fl::set<int> found_values;

    for (auto it = m.begin(); it != m.end(); ++it) {
        auto kv = *it;
        auto key = kv.first;
        auto value = kv.second;
        FL_REQUIRE_EQ(key, value);
        found_values.insert(kv.second);
    }

    fl::vector<int> found_values_vec(found_values.begin(), found_values.end());
    FL_REQUIRE_EQ(MAX_CAPACITY, found_values_vec.size());
    for (int i = 0; i < MAX_CAPACITY; ++i) {
        auto value = found_values_vec[i];
        FL_REQUIRE_EQ(value, i);
    }
}

FL_TEST_CASE("HashMap with standard iterator access") {
    fl::unordered_map<int, int> m;
    m.insert(1, 1);

    FL_REQUIRE_EQ(m.size(), 1u);

    // standard iterator access
    auto it = m.begin();
    auto entry = *it;
    FL_REQUIRE_EQ(entry.first, 1);
    FL_REQUIRE_EQ(entry.second, 1);
    ++it;
    FL_REQUIRE(it == m.end());

    auto bad_it = m.find(0);
    FL_REQUIRE(bad_it == m.end());
}

FL_TEST_CASE("at() method - bounds-checked access") {
    fl::unordered_map<int, fl::string> m;
    m.insert(5, "hello");
    m.insert(10, "world");

    // Valid access
    FL_REQUIRE_EQ(m.at(5), "hello");
    FL_REQUIRE_EQ(m.at(10), "world");

    // const version
    const fl::unordered_map<int, fl::string>& cm = m;
    FL_REQUIRE_EQ(cm.at(5), "hello");

    // Invalid access should trigger assertion (would fail in debug builds)
    // Note: In release builds without assertions, this may cause undefined behavior
    // So we don't test the failure case here
}

FL_TEST_CASE("count() method - returns 0 or 1") {
    fl::unordered_map<int, int> m;
    m.insert(1, 10);
    m.insert(2, 20);

    FL_REQUIRE_EQ(m.count(1), 1u);
    FL_REQUIRE_EQ(m.count(2), 1u);
    FL_REQUIRE_EQ(m.count(99), 0u);

    m.erase(1);
    FL_REQUIRE_EQ(m.count(1), 0u);
    FL_REQUIRE_EQ(m.count(2), 1u);
}

FL_TEST_CASE("equal_range() method") {
    fl::unordered_map<int, int> m;
    m.insert(1, 10);
    m.insert(2, 20);
    m.insert(3, 30);

    // Found element
    auto range = m.equal_range(2);
    FL_REQUIRE(range.first != m.end());
    FL_REQUIRE_EQ((*range.first).first, 2);
    FL_REQUIRE_EQ((*range.first).second, 20);
    // range.second should be one past range.first
    FL_REQUIRE(range.first != range.second);

    // Not found element
    auto range_none = m.equal_range(99);
    FL_REQUIRE(range_none.first == m.end());
    FL_REQUIRE(range_none.second == m.end());

    // const version
    const fl::unordered_map<int, int>& cm = m;
    auto crange = cm.equal_range(1);
    FL_REQUIRE(crange.first != cm.end());
    FL_REQUIRE_EQ((*crange.first).first, 1);
}

FL_TEST_CASE("max_size() method") {
    fl::unordered_map<int, int> m;
    fl::size max = m.max_size();
    // max_size should be a large number
    FL_REQUIRE(max > 0u);
    FL_REQUIRE(max > 1000u); // should be able to hold at least 1000 elements
}

FL_TEST_CASE("hash_function() and key_eq() observers") {
    fl::unordered_map<int, int> m;
    auto hash_fn = m.hash_function();
    auto eq_fn = m.key_eq();

    // Test that the hash function returns consistent values
    int key1 = 42;
    int key2 = 42;
    int key3 = 43;
    FL_REQUIRE_EQ(hash_fn(key1), hash_fn(key2));
    // Different keys likely have different hashes (not guaranteed, but probable)

    // Test that the equality function works
    FL_REQUIRE(eq_fn(key1, key2));
    FL_REQUIRE(!eq_fn(key1, key3));
}

FL_TEST_CASE("insert() returns pair<iterator, bool> - new elements") {
    fl::unordered_map<int, fl::string> m;

    // First insert of a new key should return {iterator, true}
    auto result1 = m.insert(5, "hello");
    FL_REQUIRE(result1.second == true);  // was inserted
    FL_REQUIRE(result1.first != m.end()); // valid iterator
    FL_REQUIRE_EQ((*result1.first).first, 5);
    FL_REQUIRE_EQ((*result1.first).second, "hello");
    FL_REQUIRE_EQ(m.size(), 1u);

    // Second insert with different key
    auto result2 = m.insert(10, "world");
    FL_REQUIRE(result2.second == true);  // was inserted
    FL_REQUIRE(result2.first != m.end());
    FL_REQUIRE_EQ((*result2.first).first, 10);
    FL_REQUIRE_EQ((*result2.first).second, "world");
    FL_REQUIRE_EQ(m.size(), 2u);
}

FL_TEST_CASE("insert() returns pair<iterator, bool> - duplicate keys") {
    fl::unordered_map<int, fl::string> m;

    // First insert
    auto result1 = m.insert(5, "hello");
    FL_REQUIRE(result1.second == true);
    FL_REQUIRE_EQ(m.size(), 1u);

    // Insert with same key should return {iterator, false} and update value
    auto result2 = m.insert(5, "goodbye");
    FL_REQUIRE(result2.second == false);  // not inserted (updated)
    FL_REQUIRE(result2.first != m.end());
    FL_REQUIRE_EQ((*result2.first).first, 5);
    FL_REQUIRE_EQ((*result2.first).second, "goodbye"); // value updated
    FL_REQUIRE_EQ(m.size(), 1u); // size unchanged
}

FL_TEST_CASE("insert() move version returns pair<iterator, bool>") {
    fl::unordered_map<int, fl::string> m;

    // Move insert of new key
    fl::string s1 = "movable";
    auto result1 = m.insert(7, fl::move(s1));
    FL_REQUIRE(result1.second == true);
    FL_REQUIRE(result1.first != m.end());
    FL_REQUIRE_EQ((*result1.first).first, 7);
    FL_REQUIRE_EQ((*result1.first).second, "movable");

    // Move insert of duplicate key
    fl::string s2 = "replaced";
    auto result2 = m.insert(7, fl::move(s2));
    FL_REQUIRE(result2.second == false);  // not inserted (updated)
    FL_REQUIRE_EQ((*result2.first).second, "replaced");
    FL_REQUIRE_EQ(m.size(), 1u);
}

FL_TEST_CASE("insert() return iterator is usable") {
    fl::unordered_map<int, int> m;

    auto result = m.insert(42, 100);
    FL_REQUIRE(result.second == true);

    // Use the returned iterator
    auto it = result.first;
    FL_REQUIRE(it != m.end());
    FL_REQUIRE_EQ((*it).first, 42);
    FL_REQUIRE_EQ((*it).second, 100);

    // Iterator should be incrementable
    ++it;
    FL_REQUIRE(it == m.end()); // only one element
}

FL_TEST_CASE("insert(pair) - const pair insert") {
    fl::unordered_map<int, fl::string> m;

    // Insert using pair
    fl::pair<int, string> p1(5, "hello");
    auto result1 = m.insert(p1);
    FL_REQUIRE(result1.second == true);  // was inserted
    FL_REQUIRE(result1.first != m.end());
    FL_REQUIRE_EQ((*result1.first).first, 5);
    FL_REQUIRE_EQ((*result1.first).second, "hello");
    FL_REQUIRE_EQ(m.size(), 1u);

    // Insert duplicate key with pair
    fl::pair<int, string> p2(5, "world");
    auto result2 = m.insert(p2);
    FL_REQUIRE(result2.second == false);  // not inserted (updated)
    FL_REQUIRE_EQ((*result2.first).second, "world");
    FL_REQUIRE_EQ(m.size(), 1u);

    // Insert new key with pair
    fl::pair<int, string> p3(10, "foo");
    auto result3 = m.insert(p3);
    FL_REQUIRE(result3.second == true);  // was inserted
    FL_REQUIRE_EQ((*result3.first).first, 10);
    FL_REQUIRE_EQ((*result3.first).second, "foo");
    FL_REQUIRE_EQ(m.size(), 2u);
}

FL_TEST_CASE("insert(pair) - move pair insert") {
    fl::unordered_map<int, fl::string> m;

    // Insert using moved pair
    fl::pair<int, string> p1(7, "movable");
    auto result1 = m.insert(fl::move(p1));
    FL_REQUIRE(result1.second == true);
    FL_REQUIRE(result1.first != m.end());
    FL_REQUIRE_EQ((*result1.first).first, 7);
    FL_REQUIRE_EQ((*result1.first).second, "movable");
    FL_REQUIRE_EQ(m.size(), 1u);

    // Insert duplicate key with moved pair
    fl::pair<int, string> p2(7, "replaced");
    auto result2 = m.insert(fl::move(p2));
    FL_REQUIRE(result2.second == false);  // not inserted (updated)
    FL_REQUIRE_EQ((*result2.first).second, "replaced");
    FL_REQUIRE_EQ(m.size(), 1u);
}

FL_TEST_CASE("insert(pair) - inline pair creation") {
    fl::unordered_map<int, int> m;

    // Use inline pair creation (like std::make_pair)
    auto result1 = m.insert(fl::pair<int, int>(42, 100));
    FL_REQUIRE(result1.second == true);
    FL_REQUIRE_EQ((*result1.first).first, 42);
    FL_REQUIRE_EQ((*result1.first).second, 100);

    // Update with inline pair
    auto result2 = m.insert(fl::pair<int, int>(42, 200));
    FL_REQUIRE(result2.second == false);
    FL_REQUIRE_EQ((*result2.first).second, 200);
    FL_REQUIRE_EQ(m.size(), 1u);
}

FL_TEST_CASE("insert(InputIt first, InputIt last) - range insert") {
    fl::unordered_map<int, fl::string> m;

    // Create a vector of pairs to insert
    fl::vector<fl::pair<int, string>> pairs;
    pairs.push_back(fl::pair<int, string>(1, "one"));
    pairs.push_back(fl::pair<int, string>(2, "two"));
    pairs.push_back(fl::pair<int, string>(3, "three"));
    pairs.push_back(fl::pair<int, string>(4, "four"));

    // Insert range of pairs
    m.insert(pairs.begin(), pairs.end());

    // Verify all elements were inserted
    FL_REQUIRE_EQ(m.size(), 4u);
    FL_REQUIRE_EQ(m[1], "one");
    FL_REQUIRE_EQ(m[2], "two");
    FL_REQUIRE_EQ(m[3], "three");
    FL_REQUIRE_EQ(m[4], "four");

    // Insert range with duplicate keys (should update values)
    fl::vector<fl::pair<int, string>> more_pairs;
    more_pairs.push_back(fl::pair<int, string>(2, "TWO"));  // duplicate
    more_pairs.push_back(fl::pair<int, string>(5, "five")); // new

    m.insert(more_pairs.begin(), more_pairs.end());

    // Size should be 5 (4 original + 1 new)
    FL_REQUIRE_EQ(m.size(), 5u);
    FL_REQUIRE_EQ(m[2], "TWO");  // value updated
    FL_REQUIRE_EQ(m[5], "five"); // new value
}

FL_TEST_CASE("insert(InputIt first, InputIt last) - empty range") {
    fl::unordered_map<int, int> m;
    m.insert(1, 100);

    // Insert empty range should not change the map
    fl::vector<fl::pair<int, int>> empty;
    m.insert(empty.begin(), empty.end());

    FL_REQUIRE_EQ(m.size(), 1u);
    FL_REQUIRE_EQ(m[1], 100);
}

FL_TEST_CASE("insert(initializer_list) - basic usage") {
    fl::unordered_map<int, fl::string> m;

    // Insert using initializer list syntax
    m.insert({{1, "one"}, {2, "two"}, {3, "three"}});

    // Verify all elements were inserted
    FL_REQUIRE_EQ(m.size(), 3u);
    FL_REQUIRE_EQ(m[1], "one");
    FL_REQUIRE_EQ(m[2], "two");
    FL_REQUIRE_EQ(m[3], "three");
}

FL_TEST_CASE("insert(initializer_list) - with duplicates") {
    fl::unordered_map<int, int> m;
    m.insert(1, 100);
    m.insert(2, 200);

    // Insert initializer list with some duplicates
    m.insert({{2, 222}, {3, 333}, {4, 444}});

    // Size should be 4 (original 1,2 + new 3,4)
    FL_REQUIRE_EQ(m.size(), 4u);
    FL_REQUIRE_EQ(m[1], 100);   // unchanged
    FL_REQUIRE_EQ(m[2], 222);   // updated
    FL_REQUIRE_EQ(m[3], 333);   // new
    FL_REQUIRE_EQ(m[4], 444);   // new
}

FL_TEST_CASE("insert(initializer_list) - empty list") {
    fl::unordered_map<int, int> m;
    m.insert(1, 100);

    // Insert empty initializer list
    m.insert({});

    FL_REQUIRE_EQ(m.size(), 1u);
    FL_REQUIRE_EQ(m[1], 100);
}

FL_TEST_CASE("insert(initializer_list) - complex types") {
    fl::unordered_map<int, fl::string> m;

    // Insert complex string types
    m.insert({{10, "hello"}, {20, "world"}, {30, "fastled"}});

    FL_REQUIRE_EQ(m.size(), 3u);
    FL_REQUIRE_EQ(m[10], "hello");
    FL_REQUIRE_EQ(m[20], "world");
    FL_REQUIRE_EQ(m[30], "fastled");
}

FL_TEST_CASE("insert_or_assign() - insert new elements") {
    fl::unordered_map<int, fl::string> m;

    // Insert new element
    fl::string val1 = "hello";
    auto result1 = m.insert_or_assign(5, fl::move(val1));
    FL_REQUIRE(result1.second == true);  // was inserted
    FL_REQUIRE(result1.first != m.end());
    FL_REQUIRE_EQ((*result1.first).first, 5);
    FL_REQUIRE_EQ((*result1.first).second, "hello");
    FL_REQUIRE_EQ(m.size(), 1u);

    // Insert another new element
    fl::string val2 = "world";
    auto result2 = m.insert_or_assign(10, fl::move(val2));
    FL_REQUIRE(result2.second == true);
    FL_REQUIRE_EQ((*result2.first).first, 10);
    FL_REQUIRE_EQ((*result2.first).second, "world");
    FL_REQUIRE_EQ(m.size(), 2u);
}

FL_TEST_CASE("insert_or_assign() - update existing elements") {
    fl::unordered_map<int, fl::string> m;

    // Insert initial value
    fl::string val1 = "hello";
    auto result1 = m.insert_or_assign(5, fl::move(val1));
    FL_REQUIRE(result1.second == true);
    FL_REQUIRE_EQ(m[5], "hello");

    // Update with insert_or_assign
    fl::string val2 = "goodbye";
    auto result2 = m.insert_or_assign(5, fl::move(val2));
    FL_REQUIRE(result2.second == false);  // not inserted (updated)
    FL_REQUIRE(result2.first != m.end());
    FL_REQUIRE_EQ((*result2.first).first, 5);
    FL_REQUIRE_EQ((*result2.first).second, "goodbye");
    FL_REQUIRE_EQ(m.size(), 1u);  // size unchanged
}

FL_TEST_CASE("insert_or_assign() - move key version") {
    fl::unordered_map<int, fl::string> m;

    // Insert with moved key and value
    int key1 = 42;
    fl::string val1 = "answer";
    auto result1 = m.insert_or_assign(fl::move(key1), fl::move(val1));
    FL_REQUIRE(result1.second == true);
    FL_REQUIRE_EQ((*result1.first).first, 42);
    FL_REQUIRE_EQ((*result1.first).second, "answer");

    // Update with moved key and value
    int key2 = 42;
    fl::string val2 = "new answer";
    auto result2 = m.insert_or_assign(fl::move(key2), fl::move(val2));
    FL_REQUIRE(result2.second == false);
    FL_REQUIRE_EQ((*result2.first).second, "new answer");
    FL_REQUIRE_EQ(m.size(), 1u);
}

FL_TEST_CASE("emplace() - basic usage") {
    fl::unordered_map<int, fl::string> m;

    // Emplace with key and value arguments
    auto result1 = m.emplace(5, "hello");
    FL_REQUIRE(result1.second == true);  // was inserted
    FL_REQUIRE(result1.first != m.end());
    FL_REQUIRE_EQ((*result1.first).first, 5);
    FL_REQUIRE_EQ((*result1.first).second, "hello");
    FL_REQUIRE_EQ(m.size(), 1u);

    // Emplace another element
    auto result2 = m.emplace(10, "world");
    FL_REQUIRE(result2.second == true);
    FL_REQUIRE_EQ((*result2.first).first, 10);
    FL_REQUIRE_EQ((*result2.first).second, "world");
    FL_REQUIRE_EQ(m.size(), 2u);
}

FL_TEST_CASE("emplace() - duplicate key") {
    fl::unordered_map<int, fl::string> m;

    // First emplace
    auto result1 = m.emplace(5, "hello");
    FL_REQUIRE(result1.second == true);
    FL_REQUIRE_EQ(m[5], "hello");

    // Emplace with duplicate key (should not insert, returns existing)
    auto result2 = m.emplace(5, "goodbye");
    FL_REQUIRE(result2.second == false);  // not inserted
    FL_REQUIRE_EQ((*result2.first).first, 5);
    // Note: Our emplace implementation uses insert, which updates the value
    FL_REQUIRE_EQ((*result2.first).second, "goodbye");
    FL_REQUIRE_EQ(m.size(), 1u);
}

FL_TEST_CASE("emplace() - with POD types") {
    fl::unordered_map<int, int> m;

    // Emplace simple POD types
    auto result1 = m.emplace(1, 100);
    FL_REQUIRE(result1.second == true);
    FL_REQUIRE_EQ((*result1.first).first, 1);
    FL_REQUIRE_EQ((*result1.first).second, 100);

    auto result2 = m.emplace(2, 200);
    FL_REQUIRE(result2.second == true);
    FL_REQUIRE_EQ(m.size(), 2u);
    FL_REQUIRE_EQ(m[1], 100);
    FL_REQUIRE_EQ(m[2], 200);
}

FL_TEST_CASE("emplace_hint() - basic usage") {
    fl::unordered_map<int, fl::string> m;

    // emplace_hint with hint (hint is ignored in hash maps)
    auto it1 = m.emplace_hint(m.end(), 5, "hello");
    FL_REQUIRE(it1 != m.end());
    FL_REQUIRE_EQ((*it1).first, 5);
    FL_REQUIRE_EQ((*it1).second, "hello");
    FL_REQUIRE_EQ(m.size(), 1u);

    // emplace_hint another element
    auto it2 = m.emplace_hint(m.begin(), 10, "world");
    FL_REQUIRE(it2 != m.end());
    FL_REQUIRE_EQ((*it2).first, 10);
    FL_REQUIRE_EQ((*it2).second, "world");
    FL_REQUIRE_EQ(m.size(), 2u);
}

FL_TEST_CASE("emplace_hint() - hint is ignored") {
    fl::unordered_map<int, int> m;
    m.insert(1, 100);
    m.insert(2, 200);

    // emplace_hint with arbitrary hint - should work same as emplace
    auto hint = m.find(1);
    auto it = m.emplace_hint(hint, 3, 300);
    FL_REQUIRE(it != m.end());
    FL_REQUIRE_EQ((*it).first, 3);
    FL_REQUIRE_EQ((*it).second, 300);
    FL_REQUIRE_EQ(m.size(), 3u);
}

FL_TEST_CASE("try_emplace() - insert new elements") {
    fl::unordered_map<int, fl::string> m;

    // try_emplace with new key
    auto result1 = m.try_emplace(5, "hello");
    FL_REQUIRE(result1.second == true);  // was inserted
    FL_REQUIRE(result1.first != m.end());
    FL_REQUIRE_EQ((*result1.first).first, 5);
    FL_REQUIRE_EQ((*result1.first).second, "hello");
    FL_REQUIRE_EQ(m.size(), 1u);

    // try_emplace another new element
    auto result2 = m.try_emplace(10, "world");
    FL_REQUIRE(result2.second == true);
    FL_REQUIRE_EQ((*result2.first).first, 10);
    FL_REQUIRE_EQ((*result2.first).second, "world");
    FL_REQUIRE_EQ(m.size(), 2u);
}

FL_TEST_CASE("try_emplace() - does not modify existing key") {
    fl::unordered_map<int, fl::string> m;

    // First try_emplace
    auto result1 = m.try_emplace(5, "hello");
    FL_REQUIRE(result1.second == true);
    FL_REQUIRE_EQ(m[5], "hello");

    // try_emplace with duplicate key - should NOT modify the value
    auto result2 = m.try_emplace(5, "goodbye");
    FL_REQUIRE(result2.second == false);  // not inserted
    FL_REQUIRE(result2.first != m.end());
    FL_REQUIRE_EQ((*result2.first).first, 5);
    FL_REQUIRE_EQ((*result2.first).second, "hello");  // value unchanged!
    FL_REQUIRE_EQ(m.size(), 1u);
}

FL_TEST_CASE("try_emplace() - move key version") {
    fl::unordered_map<int, fl::string> m;

    // try_emplace with moved key for new element
    int key1 = 42;
    auto result1 = m.try_emplace(fl::move(key1), "answer");
    FL_REQUIRE(result1.second == true);
    FL_REQUIRE_EQ((*result1.first).first, 42);
    FL_REQUIRE_EQ((*result1.first).second, "answer");

    // try_emplace with moved key for duplicate - key should NOT be moved
    int key2 = 42;
    auto result2 = m.try_emplace(fl::move(key2), "new answer");
    FL_REQUIRE(result2.second == false);  // not inserted
    FL_REQUIRE_EQ((*result2.first).second, "answer");  // value unchanged
    FL_REQUIRE_EQ(m.size(), 1u);
}

FL_TEST_CASE("try_emplace() - with POD types") {
    fl::unordered_map<int, int> m;

    // try_emplace simple POD types
    auto result1 = m.try_emplace(1, 100);
    FL_REQUIRE(result1.second == true);
    FL_REQUIRE_EQ((*result1.first).first, 1);
    FL_REQUIRE_EQ((*result1.first).second, 100);

    // Duplicate key
    auto result2 = m.try_emplace(1, 999);
    FL_REQUIRE(result2.second == false);
    FL_REQUIRE_EQ((*result2.first).second, 100);  // value unchanged
    FL_REQUIRE_EQ(m.size(), 1u);
}

FL_TEST_CASE("try_emplace() - constructs value in place") {
    fl::unordered_map<int, fl::string> m;

    // try_emplace constructs value from args
    auto result = m.try_emplace(1, "constructed");
    FL_REQUIRE(result.second == true);
    FL_REQUIRE_EQ(m[1], "constructed");

    // Verify no construction happens on duplicate
    auto result2 = m.try_emplace(1, "not constructed");
    FL_REQUIRE(result2.second == false);
    FL_REQUIRE_EQ(m[1], "constructed");  // still the original
}

FL_TEST_CASE("try_emplace() vs emplace() - behavior difference") {
    fl::unordered_map<int, fl::string> m;

    // Both insert new keys similarly
    m.try_emplace(1, "one");
    m.emplace(2, "two");
    FL_REQUIRE_EQ(m[1], "one");
    FL_REQUIRE_EQ(m[2], "two");

    // Difference: try_emplace does NOT update existing key
    auto result1 = m.try_emplace(1, "ONE");
    FL_REQUIRE(result1.second == false);
    FL_REQUIRE_EQ(m[1], "one");  // unchanged

    // emplace DOES update existing key (in our implementation)
    auto result2 = m.emplace(2, "TWO");
    FL_REQUIRE(result2.second == false);
    FL_REQUIRE_EQ(m[2], "TWO");  // updated
}

// Phase 3: Constructors & Assignment Operators Tests

FL_TEST_CASE("Copy constructor - basic usage") {
    fl::unordered_map<int, fl::string> m1;
    m1.insert(1, "one");
    m1.insert(2, "two");
    m1.insert(3, "three");
    FL_REQUIRE_EQ(m1.size(), 3u);

    // Copy construct
    fl::unordered_map<int, fl::string> m2(m1);

    // Verify m2 has same contents
    FL_REQUIRE_EQ(m2.size(), 3u);
    FL_REQUIRE_EQ(m2[1], "one");
    FL_REQUIRE_EQ(m2[2], "two");
    FL_REQUIRE_EQ(m2[3], "three");

    // Verify m1 is unchanged
    FL_REQUIRE_EQ(m1.size(), 3u);
    FL_REQUIRE_EQ(m1[1], "one");

    // Verify they are independent (modifying m2 doesn't affect m1)
    m2[1] = "ONE";
    FL_REQUIRE_EQ(m2[1], "ONE");
    FL_REQUIRE_EQ(m1[1], "one");  // unchanged
}

FL_TEST_CASE("Copy constructor - empty map") {
    fl::unordered_map<int, int> m1;
    FL_REQUIRE_EQ(m1.size(), 0u);

    fl::unordered_map<int, int> m2(m1);
    FL_REQUIRE_EQ(m2.size(), 0u);
    FL_REQUIRE(m2.empty());

    // Can still insert into copied empty map
    m2.insert(1, 100);
    FL_REQUIRE_EQ(m2.size(), 1u);
    FL_REQUIRE_EQ(m1.size(), 0u);  // original unchanged
}

FL_TEST_CASE("Copy constructor - with tombstones") {
    fl::unordered_map<int, int> m1;
    m1.insert(1, 10);
    m1.insert(2, 20);
    m1.insert(3, 30);
    m1.erase(2);  // Create a tombstone
    FL_REQUIRE_EQ(m1.size(), 2u);

    // Copy should only copy live entries, not tombstones
    fl::unordered_map<int, int> m2(m1);
    FL_REQUIRE_EQ(m2.size(), 2u);
    FL_REQUIRE_EQ(m2[1], 10);
    FL_REQUIRE_EQ(m2[3], 30);
    FL_REQUIRE_EQ(m2.count(2), 0u);  // tombstone not copied
}

FL_TEST_CASE("Move constructor - basic usage") {
    fl::unordered_map<int, fl::string> m1;
    m1.insert(1, "one");
    m1.insert(2, "two");
    m1.insert(3, "three");
    FL_REQUIRE_EQ(m1.size(), 3u);

    // Move construct
    fl::unordered_map<int, fl::string> m2(fl::move(m1));

    // Verify m2 has the contents
    FL_REQUIRE_EQ(m2.size(), 3u);
    FL_REQUIRE_EQ(m2[1], "one");
    FL_REQUIRE_EQ(m2[2], "two");
    FL_REQUIRE_EQ(m2[3], "three");

    // Verify m1 is in valid empty state
    FL_REQUIRE_EQ(m1.size(), 0u);
    FL_REQUIRE(m1.empty());
}

FL_TEST_CASE("Move constructor - empty map") {
    fl::unordered_map<int, int> m1;
    FL_REQUIRE_EQ(m1.size(), 0u);

    fl::unordered_map<int, int> m2(fl::move(m1));
    FL_REQUIRE_EQ(m2.size(), 0u);
    FL_REQUIRE(m2.empty());

    // Both should be in valid state
    m2.insert(1, 100);
    FL_REQUIRE_EQ(m2.size(), 1u);
}

FL_TEST_CASE("Range constructor - from vector") {
    fl::vector<fl::pair<int, string>> pairs;
    pairs.push_back(fl::pair<int, string>(1, "one"));
    pairs.push_back(fl::pair<int, string>(2, "two"));
    pairs.push_back(fl::pair<int, string>(3, "three"));

    // Construct from range
    fl::unordered_map<int, fl::string> m(pairs.begin(), pairs.end());

    FL_REQUIRE_EQ(m.size(), 3u);
    FL_REQUIRE_EQ(m[1], "one");
    FL_REQUIRE_EQ(m[2], "two");
    FL_REQUIRE_EQ(m[3], "three");
}

FL_TEST_CASE("Range constructor - empty range") {
    fl::vector<fl::pair<int, int>> empty;

    fl::unordered_map<int, int> m(empty.begin(), empty.end());
    FL_REQUIRE_EQ(m.size(), 0u);
    FL_REQUIRE(m.empty());
}

FL_TEST_CASE("Range constructor - with duplicates") {
    fl::vector<fl::pair<int, int>> pairs;
    pairs.push_back(fl::pair<int, int>(1, 100));
    pairs.push_back(fl::pair<int, int>(2, 200));
    pairs.push_back(fl::pair<int, int>(1, 111));  // duplicate key

    fl::unordered_map<int, int> m(pairs.begin(), pairs.end());

    // Size should be 2 (keys 1 and 2)
    FL_REQUIRE_EQ(m.size(), 2u);
    FL_REQUIRE_EQ(m[1], 111);  // last value for key 1
    FL_REQUIRE_EQ(m[2], 200);
}

FL_TEST_CASE("Initializer list constructor - basic usage") {
    fl::unordered_map<int, fl::string> m({{1, "one"}, {2, "two"}, {3, "three"}});

    FL_REQUIRE_EQ(m.size(), 3u);
    FL_REQUIRE_EQ(m[1], "one");
    FL_REQUIRE_EQ(m[2], "two");
    FL_REQUIRE_EQ(m[3], "three");
}

FL_TEST_CASE("Initializer list constructor - empty list") {
    fl::unordered_map<int, int> m({});
    FL_REQUIRE_EQ(m.size(), 0u);
    FL_REQUIRE(m.empty());
}

FL_TEST_CASE("Initializer list constructor - with duplicates") {
    fl::unordered_map<int, int> m({{1, 100}, {2, 200}, {1, 111}});

    // Size should be 2 (keys 1 and 2)
    FL_REQUIRE_EQ(m.size(), 2u);
    FL_REQUIRE_EQ(m[1], 111);  // last value for key 1
    FL_REQUIRE_EQ(m[2], 200);
}

FL_TEST_CASE("Constructor with hash and equal parameters") {
    // Custom hash and equality functors
    fl::Hash<int> custom_hash;
    fl::EqualTo<int> custom_equal;

    fl::unordered_map<int, fl::string> m(16, custom_hash, custom_equal);

    // Verify it's usable
    m.insert(1, "one");
    m.insert(2, "two");
    FL_REQUIRE_EQ(m.size(), 2u);
    FL_REQUIRE_EQ(m[1], "one");
    FL_REQUIRE_EQ(m[2], "two");

    // Verify hash and equal functions work
    auto hash_fn = m.hash_function();
    auto eq_fn = m.key_eq();
    FL_REQUIRE_EQ(hash_fn(5), hash_fn(5));
    FL_REQUIRE(eq_fn(5, 5));
    FL_REQUIRE(!eq_fn(5, 6));
}

FL_TEST_CASE("Copy assignment operator - basic usage") {
    fl::unordered_map<int, fl::string> m1;
    m1.insert(1, "one");
    m1.insert(2, "two");
    m1.insert(3, "three");

    fl::unordered_map<int, fl::string> m2;
    m2.insert(99, "old");

    // Copy assign
    m2 = m1;

    // Verify m2 has same contents as m1
    FL_REQUIRE_EQ(m2.size(), 3u);
    FL_REQUIRE_EQ(m2[1], "one");
    FL_REQUIRE_EQ(m2[2], "two");
    FL_REQUIRE_EQ(m2[3], "three");
    FL_REQUIRE_EQ(m2.count(99), 0u);  // old content gone

    // Verify m1 is unchanged
    FL_REQUIRE_EQ(m1.size(), 3u);
    FL_REQUIRE_EQ(m1[1], "one");

    // Verify independence
    m2[1] = "ONE";
    FL_REQUIRE_EQ(m2[1], "ONE");
    FL_REQUIRE_EQ(m1[1], "one");
}

FL_TEST_CASE("Copy assignment operator - self assignment") {
    fl::unordered_map<int, fl::string> m;
    m.insert(1, "one");
    m.insert(2, "two");

    // Self assignment
    FL_DISABLE_WARNING_PUSH
    FL_DISABLE_WARNING_SELF_ASSIGN_OVERLOADED
    m = m;
    FL_DISABLE_WARNING_POP

    // Should be unchanged
    FL_REQUIRE_EQ(m.size(), 2u);
    FL_REQUIRE_EQ(m[1], "one");
    FL_REQUIRE_EQ(m[2], "two");
}

FL_TEST_CASE("Copy assignment operator - to empty map") {
    fl::unordered_map<int, int> m1;
    m1.insert(1, 10);
    m1.insert(2, 20);

    fl::unordered_map<int, int> m2;  // empty
    m2 = m1;

    FL_REQUIRE_EQ(m2.size(), 2u);
    FL_REQUIRE_EQ(m2[1], 10);
    FL_REQUIRE_EQ(m2[2], 20);
}

FL_TEST_CASE("Copy assignment operator - from empty map") {
    fl::unordered_map<int, int> m1;  // empty

    fl::unordered_map<int, int> m2;
    m2.insert(1, 10);
    m2.insert(2, 20);

    m2 = m1;

    FL_REQUIRE_EQ(m2.size(), 0u);
    FL_REQUIRE(m2.empty());
}

FL_TEST_CASE("Move assignment operator - basic usage") {
    fl::unordered_map<int, fl::string> m1;
    m1.insert(1, "one");
    m1.insert(2, "two");
    m1.insert(3, "three");

    fl::unordered_map<int, fl::string> m2;
    m2.insert(99, "old");

    // Move assign
    m2 = fl::move(m1);

    // Verify m2 has the contents
    FL_REQUIRE_EQ(m2.size(), 3u);
    FL_REQUIRE_EQ(m2[1], "one");
    FL_REQUIRE_EQ(m2[2], "two");
    FL_REQUIRE_EQ(m2[3], "three");
    FL_REQUIRE_EQ(m2.count(99), 0u);  // old content gone

    // Verify m1 is in valid empty state
    FL_REQUIRE_EQ(m1.size(), 0u);
    FL_REQUIRE(m1.empty());
}

FL_TEST_CASE("Move assignment operator - self assignment") {
    fl::unordered_map<int, fl::string> m;
    m.insert(1, "one");
    m.insert(2, "two");

    // Self assignment (unusual but should be safe)
    m = fl::move(m);

    // Should still be valid (implementation dependent behavior)
    // At minimum, it should not crash
}

FL_TEST_CASE("Move assignment operator - from empty map") {
    fl::unordered_map<int, int> m1;  // empty

    fl::unordered_map<int, int> m2;
    m2.insert(1, 10);
    m2.insert(2, 20);

    m2 = fl::move(m1);

    FL_REQUIRE_EQ(m2.size(), 0u);
    FL_REQUIRE(m2.empty());
}

FL_TEST_CASE("Initializer list assignment operator - basic usage") {
    fl::unordered_map<int, fl::string> m;
    m.insert(99, "old");
    FL_REQUIRE_EQ(m.size(), 1u);

    // Assign from initializer list
    m = {{1, "one"}, {2, "two"}, {3, "three"}};

    FL_REQUIRE_EQ(m.size(), 3u);
    FL_REQUIRE_EQ(m[1], "one");
    FL_REQUIRE_EQ(m[2], "two");
    FL_REQUIRE_EQ(m[3], "three");
    FL_REQUIRE_EQ(m.count(99), 0u);  // old content gone
}

FL_TEST_CASE("Initializer list assignment operator - empty list") {
    fl::unordered_map<int, int> m;
    m.insert(1, 10);
    m.insert(2, 20);

    // Assign empty list
    m = {};

    FL_REQUIRE_EQ(m.size(), 0u);
    FL_REQUIRE(m.empty());
}

FL_TEST_CASE("Initializer list assignment operator - with duplicates") {
    fl::unordered_map<int, int> m;
    m.insert(99, 999);

    m = {{1, 100}, {2, 200}, {1, 111}};

    // Size should be 2 (keys 1 and 2)
    FL_REQUIRE_EQ(m.size(), 2u);
    FL_REQUIRE_EQ(m[1], 111);  // last value for key 1
    FL_REQUIRE_EQ(m[2], 200);
    FL_REQUIRE_EQ(m.count(99), 0u);  // old content gone
}

FL_TEST_CASE("Chained assignments") {
    fl::unordered_map<int, fl::string> m1;
    m1.insert(1, "one");
    m1.insert(2, "two");

    fl::unordered_map<int, fl::string> m2;
    fl::unordered_map<int, fl::string> m3;

    // Chained copy assignment
    m3 = m2 = m1;

    FL_REQUIRE_EQ(m3.size(), 2u);
    FL_REQUIRE_EQ(m3[1], "one");
    FL_REQUIRE_EQ(m3[2], "two");

    FL_REQUIRE_EQ(m2.size(), 2u);
    FL_REQUIRE_EQ(m2[1], "one");
}

// Phase 4: Erase & Swap Tests

FL_TEST_CASE("erase(const_iterator first, const_iterator last) - basic range") {
    fl::unordered_map<int, fl::string> m;
    m.insert(1, "one");
    m.insert(2, "two");
    m.insert(3, "three");
    m.insert(4, "four");
    m.insert(5, "five");
    FL_REQUIRE_EQ(m.size(), 5u);

    // Erase range from second to fourth element (not including fourth)
    auto it_begin = m.begin();
    ++it_begin; // skip first element
    auto it_end = it_begin;
    ++it_end;
    ++it_end; // advance two more

    auto result = m.erase(it_begin, it_end);
    FL_REQUIRE(result != m.end());
    FL_REQUIRE_EQ(m.size(), 3u);
}

FL_TEST_CASE("erase(const_iterator first, const_iterator last) - erase all") {
    fl::unordered_map<int, int> m;
    m.insert(1, 10);
    m.insert(2, 20);
    m.insert(3, 30);
    FL_REQUIRE_EQ(m.size(), 3u);

    // Erase entire range
    auto result = m.erase(m.begin(), m.end());
    FL_REQUIRE(result == m.end());
    FL_REQUIRE_EQ(m.size(), 0u);
    FL_REQUIRE(m.empty());
}

FL_TEST_CASE("erase(const_iterator first, const_iterator last) - empty range") {
    fl::unordered_map<int, int> m;
    m.insert(1, 10);
    m.insert(2, 20);
    m.insert(3, 30);
    FL_REQUIRE_EQ(m.size(), 3u);

    // Erase empty range (first == last)
    auto it = m.begin();
    m.erase(it, it);
    FL_REQUIRE_EQ(m.size(), 3u); // size unchanged
}

FL_TEST_CASE("erase(const_iterator first, const_iterator last) - single element") {
    fl::unordered_map<int, fl::string> m;
    m.insert(1, "one");
    m.insert(2, "two");
    m.insert(3, "three");
    FL_REQUIRE_EQ(m.size(), 3u);

    // Erase single element using range
    auto it_begin = m.begin();
    ++it_begin; // point to second element
    auto it_end = it_begin;
    ++it_end; // one past

    auto result = m.erase(it_begin, it_end);
    FL_REQUIRE(result != m.end());
    FL_REQUIRE_EQ(m.size(), 2u);
}

FL_TEST_CASE("erase(const_iterator first, const_iterator last) - after erase") {
    fl::unordered_map<int, int> m;
    for (int i = 1; i <= 10; ++i) {
        m.insert(i, i * 10);
    }
    FL_REQUIRE_EQ(m.size(), 10u);

    // Erase first half
    auto mid = m.begin();
    for (int i = 0; i < 5; ++i) {
        ++mid;
    }
    auto result = m.erase(m.begin(), mid);

    // Verify size
    FL_REQUIRE_EQ(m.size(), 5u);
    FL_REQUIRE(result != m.end());
}

FL_TEST_CASE("swap() - basic usage") {
    fl::unordered_map<int, fl::string> m1;
    m1.insert(1, "one");
    m1.insert(2, "two");
    m1.insert(3, "three");

    fl::unordered_map<int, fl::string> m2;
    m2.insert(10, "ten");
    m2.insert(20, "twenty");

    // Swap contents
    m1.swap(m2);

    // Verify m1 now has m2's old contents
    FL_REQUIRE_EQ(m1.size(), 2u);
    FL_REQUIRE_EQ(m1[10], "ten");
    FL_REQUIRE_EQ(m1[20], "twenty");
    FL_REQUIRE_EQ(m1.count(1), 0u);

    // Verify m2 now has m1's old contents
    FL_REQUIRE_EQ(m2.size(), 3u);
    FL_REQUIRE_EQ(m2[1], "one");
    FL_REQUIRE_EQ(m2[2], "two");
    FL_REQUIRE_EQ(m2[3], "three");
    FL_REQUIRE_EQ(m2.count(10), 0u);
}

FL_TEST_CASE("swap() - with empty map") {
    fl::unordered_map<int, int> m1;
    m1.insert(1, 10);
    m1.insert(2, 20);
    m1.insert(3, 30);

    fl::unordered_map<int, int> m2; // empty

    m1.swap(m2);

    // m1 should now be empty
    FL_REQUIRE_EQ(m1.size(), 0u);
    FL_REQUIRE(m1.empty());

    // m2 should have old m1 contents
    FL_REQUIRE_EQ(m2.size(), 3u);
    FL_REQUIRE_EQ(m2[1], 10);
    FL_REQUIRE_EQ(m2[2], 20);
    FL_REQUIRE_EQ(m2[3], 30);
}

FL_TEST_CASE("swap() - two empty maps") {
    fl::unordered_map<int, int> m1;
    fl::unordered_map<int, int> m2;

    m1.swap(m2);

    FL_REQUIRE(m1.empty());
    FL_REQUIRE(m2.empty());
}

FL_TEST_CASE("swap() - preserves independent state") {
    fl::unordered_map<int, int> m1;
    m1.insert(1, 100);
    fl::unordered_map<int, int> m2;
    m2.insert(2, 200);

    m1.swap(m2);

    // Modify m1 and verify m2 is unaffected
    m1[2] = 999;
    FL_REQUIRE_EQ(m1[2], 999);
    FL_REQUIRE_EQ(m2[1], 100);  // m2 unchanged

    // Modify m2 and verify m1 is unaffected
    m2[1] = 777;
    FL_REQUIRE_EQ(m2[1], 777);
    FL_REQUIRE_EQ(m1[2], 999);  // m1 unchanged
}

FL_TEST_CASE("swap() - different capacities") {
    fl::unordered_map<int, int> m1(4);  // small capacity
    m1.insert(1, 10);

    fl::unordered_map<int, int> m2(64); // large capacity
    for (int i = 10; i < 20; ++i) {
        m2.insert(i, i * 10);
    }

    fl::size cap1_before = m1.capacity();
    fl::size cap2_before = m2.capacity();

    m1.swap(m2);

    // Capacities should be swapped
    FL_REQUIRE_EQ(m1.capacity(), cap2_before);
    FL_REQUIRE_EQ(m2.capacity(), cap1_before);

    // Contents should be swapped
    FL_REQUIRE_EQ(m1.size(), 10u);
    FL_REQUIRE_EQ(m2.size(), 1u);
    FL_REQUIRE_EQ(m2[1], 10);
    FL_REQUIRE_EQ(m1[10], 100);
}

FL_TEST_CASE("swap() - with tombstones") {
    fl::unordered_map<int, int> m1;
    m1.insert(1, 10);
    m1.insert(2, 20);
    m1.insert(3, 30);
    m1.erase(2); // create tombstone
    FL_REQUIRE_EQ(m1.size(), 2u);

    fl::unordered_map<int, int> m2;
    m2.insert(100, 1000);

    m1.swap(m2);

    // m1 should have m2's contents
    FL_REQUIRE_EQ(m1.size(), 1u);
    FL_REQUIRE_EQ(m1[100], 1000);

    // m2 should have m1's contents (including tombstone state)
    FL_REQUIRE_EQ(m2.size(), 2u);
    FL_REQUIRE_EQ(m2[1], 10);
    FL_REQUIRE_EQ(m2[3], 30);
    FL_REQUIRE_EQ(m2.count(2), 0u); // still deleted
}

// Phase 6: Hash Policy Interface Tests

FL_TEST_CASE("load_factor() - basic usage") {
    fl::unordered_map<int, int> m(8);  // 8 buckets
    FL_REQUIRE_EQ(m.size(), 0u);
    FL_REQUIRE_EQ(m.bucket_count(), 8u);

    // Empty map has 0 load factor
    FL_REQUIRE_EQ(m.load_factor(), 0.0f);

    // Add 2 elements: load_factor = 2/8 = 0.25
    m.insert(1, 10);
    m.insert(2, 20);
    FL_REQUIRE_EQ(m.size(), 2u);
    float lf = m.load_factor();
    FL_REQUIRE(lf >= 0.24f);
    FL_REQUIRE(lf <= 0.26f);  // approximately 0.25

    // Add 2 more: load_factor = 4/8 = 0.5
    m.insert(3, 30);
    m.insert(4, 40);
    lf = m.load_factor();
    FL_REQUIRE(lf >= 0.49f);
    FL_REQUIRE(lf <= 0.51f);  // approximately 0.5
}

FL_TEST_CASE("load_factor() - after rehash") {
    fl::unordered_map<int, int> m(8);

    // Fill to trigger rehash
    for (int i = 0; i < 10; ++i) {
        m.insert(i, i * 10);
    }

    // After rehash, load factor should be lower
    fl::size buckets = m.bucket_count();
    fl::size size = m.size();
    float expected_lf = static_cast<float>(size) / static_cast<float>(buckets);
    float actual_lf = m.load_factor();

    FL_REQUIRE(actual_lf >= expected_lf - 0.01f);
    FL_REQUIRE(actual_lf <= expected_lf + 0.01f);
}

FL_TEST_CASE("max_load_factor() - default value") {
    fl::unordered_map<int, int> m;

    // Default max load factor should be 0.7
    float max_lf = m.max_load_factor();
    FL_REQUIRE(max_lf >= 0.69f);
    FL_REQUIRE(max_lf <= 0.71f);
}

FL_TEST_CASE("max_load_factor() - custom value") {
    fl::unordered_map<int, int> m(8, 0.5f);  // Set max load factor to 0.5

    float max_lf = m.max_load_factor();
    FL_REQUIRE(max_lf >= 0.49f);
    FL_REQUIRE(max_lf <= 0.51f);
}

FL_TEST_CASE("max_load_factor(float) - set new value") {
    fl::unordered_map<int, int> m;

    // Set max load factor to 0.6
    m.max_load_factor(0.6f);
    float max_lf = m.max_load_factor();
    FL_REQUIRE(max_lf >= 0.59f);
    FL_REQUIRE(max_lf <= 0.61f);

    // Set max load factor to 0.9
    m.max_load_factor(0.9f);
    max_lf = m.max_load_factor();
    FL_REQUIRE(max_lf >= 0.89f);
    FL_REQUIRE(max_lf <= 0.91f);
}

FL_TEST_CASE("max_load_factor(float) - clamping") {
    fl::unordered_map<int, int> m;

    // Values should be clamped to [0, 1]
    m.max_load_factor(1.5f);  // Should clamp to 1.0
    float max_lf = m.max_load_factor();
    FL_REQUIRE(max_lf >= 0.99f);
    FL_REQUIRE(max_lf <= 1.01f);

    m.max_load_factor(-0.5f);  // Should clamp to 0.0
    max_lf = m.max_load_factor();
    FL_REQUIRE(max_lf >= 0.0f);
    FL_REQUIRE(max_lf <= 0.01f);
}

FL_TEST_CASE("bucket_count() - basic usage") {
    fl::unordered_map<int, int> m1(4);
    FL_REQUIRE_EQ(m1.bucket_count(), 4u);

    fl::unordered_map<int, int> m2(16);
    FL_REQUIRE_EQ(m2.bucket_count(), 16u);

    fl::unordered_map<int, int> m3(100);
    // bucket_count should be next power of 2
    FL_REQUIRE_EQ(m3.bucket_count(), 128u);
}

FL_TEST_CASE("bucket_count() - after rehash") {
    fl::unordered_map<int, int> m(8);
    FL_REQUIRE_EQ(m.bucket_count(), 8u);

    // Fill to trigger automatic rehash
    for (int i = 0; i < 20; ++i) {
        m.insert(i, i * 10);
    }

    // Bucket count should have increased
    FL_REQUIRE(m.bucket_count() > 8u);
}

FL_TEST_CASE("rehash() - increase buckets") {
    fl::unordered_map<int, int> m(8);
    m.insert(1, 10);
    m.insert(2, 20);
    m.insert(3, 30);
    FL_REQUIRE_EQ(m.size(), 3u);
    FL_REQUIRE_EQ(m.bucket_count(), 8u);

    // Rehash to 32 buckets
    m.rehash(32);

    // Verify bucket count increased
    FL_REQUIRE_EQ(m.bucket_count(), 32u);

    // Verify all elements still present
    FL_REQUIRE_EQ(m.size(), 3u);
    FL_REQUIRE_EQ(m[1], 10);
    FL_REQUIRE_EQ(m[2], 20);
    FL_REQUIRE_EQ(m[3], 30);
}

namespace {
// Tracks what a container takes from its memory resource.
class CountingResource : public fl::memory_resource {
  public:
    fl::size total = 0;
    fl::size live = 0;

  protected:
    void* do_allocate(fl::size bytes) FL_NO_EXCEPT override {
        total += bytes;
        live += bytes;
        return fl::default_memory_resource()->allocate(bytes);
    }
    void do_deallocate(void* p, fl::size bytes) FL_NO_EXCEPT override {
        live -= bytes;
        fl::default_memory_resource()->deallocate(p, bytes);
    }
};

struct BigValue {
    fl::u8 bytes[512] = {};
};
} // namespace

// The old buckets must not be copied onto the stack: with RpcEntry values that
// frame took 3.7 KB of the ESP32-C6 loop task's 8 KB stack.
FL_TEST_CASE("rehash() - scratch buckets come from the memory resource #2993") {
    CountingResource resource;
    {
        fl::unordered_map<int, BigValue> m(&resource);
        for (int i = 0; i < 4; ++i) {
            BigValue v;
            v.bytes[0] = static_cast<fl::u8>(i + 1);
            m.insert(i, v);
        }
        FL_REQUIRE_EQ(m.bucket_count(), 8u);
        FL_REQUIRE_EQ(resource.total, 0u);  // still in the inline buckets

        m.rehash(16);

        FL_REQUIRE_EQ(m.bucket_count(), 16u);
        // 16 new buckets plus a scratch copy of the 8 inline ones.
        FL_CHECK_GE(resource.total, (16u + 8u) * sizeof(BigValue));
        FL_REQUIRE_EQ(m.size(), 4u);
        for (int i = 0; i < 4; ++i) {
            FL_CHECK_EQ(static_cast<int>(m[i].bytes[0]), i + 1);
        }
    }
    FL_CHECK_EQ(resource.live, 0u);
}

namespace {
// Hands out `budget` allocations, then fails.
class LimitedResource : public fl::memory_resource {
  public:
    explicit LimitedResource(int n) FL_NO_EXCEPT : budget(n) {}
    int budget;

  protected:
    void* do_allocate(fl::size bytes) FL_NO_EXCEPT override {
        if (budget <= 0) return nullptr;
        --budget;
        return fl::default_memory_resource()->allocate(bytes);
    }
    void do_deallocate(void* p, fl::size bytes) FL_NO_EXCEPT override {
        fl::default_memory_resource()->deallocate(p, bytes);
    }
};

using SmallMap = fl::unordered_map<int, int>;

// Fills a map that cannot grow, then checks that a new key is refused, the old
// entries survive, and existing keys can still be updated.
template <typename Insert>
void checkRefusesWhenFull(int budget, Insert insert) {
    LimitedResource resource(budget);
    SmallMap m(&resource);
    const int cap = static_cast<int>(m.bucket_count());
    for (int i = 0; i < cap; ++i) {
        FL_REQUIRE(insert(m, i, i + 100).second);
    }
    FL_REQUIRE_EQ(m.bucket_count(), static_cast<fl::size>(cap));

    auto refused = insert(m, cap, 1);
    FL_CHECK_FALSE(refused.second);
    FL_CHECK(refused.first == m.end());
    FL_CHECK(m.find(cap) == m.end());
    FL_REQUIRE_EQ(m.size(), static_cast<fl::size>(cap));
    for (int i = 0; i < cap; ++i) {
        auto it = m.find(i);
        FL_REQUIRE(it != m.end());
        FL_CHECK_EQ((*it).second, i + 100);
    }

    auto existing = insert(m, 0, 7);
    FL_CHECK_FALSE(existing.second);
    FL_CHECK(existing.first == m.find(0));
}
} // namespace

FL_TEST_CASE("insert into a full map that cannot grow is refused #2993") {
    // 0: no scratch memory.
    const int budget = 0;
    checkRefusesWhenFull(budget, [](SmallMap& m, const int& k, const int& v) { return m.insert(k, v); });
    checkRefusesWhenFull(budget, [](SmallMap& m, int k, int v) { return m.insert(fl::move(k), fl::move(v)); });
    checkRefusesWhenFull(budget, [](SmallMap& m, const int& k, int v) { return m.insert_or_assign(k, fl::move(v)); });
    checkRefusesWhenFull(budget, [](SmallMap& m, int k, int v) { return m.insert_or_assign(fl::move(k), fl::move(v)); });
    checkRefusesWhenFull(budget, [](SmallMap& m, const int& k, int v) { return m.try_emplace(k, v); });
    checkRefusesWhenFull(budget, [](SmallMap& m, int k, int v) { return m.try_emplace(fl::move(k), v); });
}

FL_TEST_CASE("a full map that cannot grow reuses a deleted bucket #2993") {
    LimitedResource resource(0);
    SmallMap m(&resource);
    const int cap = static_cast<int>(m.bucket_count());
    for (int i = 0; i < cap; ++i) {
        m.insert(i, i + 100);
    }
    m.erase(3);

    auto inserted = m.insert(cap, 7);
    FL_CHECK(inserted.second);
    FL_REQUIRE(m.find(cap) != m.end());
    FL_CHECK_EQ((*m.find(cap)).second, 7);
    FL_CHECK_EQ(m.size(), static_cast<fl::size>(cap));
    FL_CHECK_FALSE(m.insert(cap + 1, 1).second);  // full again
}

FL_TEST_CASE("a map that cannot grow survives many erases and inserts #2993") {
    LimitedResource resource(0);
    SmallMap m(&resource);
    const int cap = static_cast<int>(m.bucket_count());
    for (int i = 0; i < cap; ++i) {
        m.insert(i, i + 100);
    }
    // Always holds the newest `cap` keys.
    for (int next = cap; next < 200; ++next) {
        m.erase(next - cap);
        FL_REQUIRE(m.insert(next, next + 100).second);
        FL_REQUIRE_EQ(m.size(), static_cast<fl::size>(cap));
        for (int i = next - cap + 1; i <= next; ++i) {
            auto it = m.find(i);
            FL_REQUIRE(it != m.end());
            FL_REQUIRE_EQ((*it).second, i + 100);
        }
    }
}

FL_TEST_CASE("a failed bucket allocation keeps the existing entries #2993") {
    LimitedResource resource(1);  // enough for the scratch, not the new buckets
    SmallMap m(&resource);
    for (int i = 0; i < 4; ++i) {
        m.insert(i, i + 100);
    }
    m.rehash(256);
    FL_REQUIRE_EQ(m.size(), 4u);
    for (int i = 0; i < 4; ++i) {
        auto it = m.find(i);
        FL_REQUIRE(it != m.end());
        FL_CHECK_EQ((*it).second, i + 100);
    }
}

namespace {
int plainKey(int k, const int*) { return k; }
fl::string plainKey(int k, const fl::string*) {
    fl::string s("a key long enough to live on the heap ");
    s.append(k);
    return s;
}

// Runs random operations on `m` and on a plain table of present/value, and
// checks that both always agree. `refusals_ok`: the map may not grow, so it
// may refuse a new key, but only when every bucket is in use.
template <typename Key, typename Map>
void compareWithModel(Map& m, int key_range, int steps, fl::u32 seed, bool refusals_ok) {
    fl::vector<int> value;  // -1: absent
    value.resize(static_cast<fl::size>(key_range), -1);
    int live = 0;
    fl::u32 rng = seed;
    auto next = [&rng](int n) {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<int>((rng >> 8) % static_cast<fl::u32>(n));
    };

    for (int step = 0; step < steps; ++step) {
        const int k = next(key_range);
        const Key key = plainKey(k, static_cast<const Key*>(nullptr));
        // Alternate between phases that mostly fill and mostly empty the map.
        const bool filling = (step / (key_range * 2)) % 2 == 0;
        const int op = next(10);
        if (op == 9) {
            auto it = m.find(key);
            FL_REQUIRE_EQ(it != m.end(), value[k] >= 0);
            if (it != m.end()) {
                m.erase(it);
                value[k] = -1;
                --live;
            }
        } else if (op < (filling ? 3 : 6)) {
            FL_REQUIRE_EQ(m.erase(key), value[k] >= 0);
            if (value[k] >= 0) {
                value[k] = -1;
                --live;
            }
        } else {
            const bool is_new = value[k] < 0;
            const int how = next(refusals_ok ? 3 : 4);
            bool stored = true;
            if (how == 3) {
                m[key] = step;
            } else {
                auto r = how == 0   ? m.insert(key, step)
                         : how == 1 ? m.insert_or_assign(key, int(step))
                                    : m.try_emplace(key, step);
                stored = r.first != m.end();
                FL_REQUIRE_EQ(r.second, is_new && stored);
                if (!stored) {
                    FL_REQUIRE(refusals_ok);
                    FL_REQUIRE(is_new);
                    FL_REQUIRE_EQ(m.size(), m.bucket_count());
                }
            }
            if (stored && (is_new || how != 2)) {
                value[k] = step;
            }
            live += is_new && stored;
        }

        FL_REQUIRE_EQ(m.size(), static_cast<fl::size>(live));
        const int* found = m.find_value(key);
        FL_REQUIRE_EQ(found != nullptr, value[k] >= 0);
        if (step % 16 == 0 || step == steps - 1) {
            for (int i = 0; i < key_range; ++i) {
                const int* v = m.find_value(plainKey(i, static_cast<const Key*>(nullptr)));
                FL_REQUIRE_EQ(v ? *v : -1, value[i]);
            }
            int visited = 0;
            for (auto it = m.begin(); it != m.end(); ++it) {
                ++visited;
            }
            FL_REQUIRE_EQ(visited, live);
        }
    }
}

// Every key lands in the same bucket.
struct SameHash {
    fl::u32 operator()(int) const FL_NO_EXCEPT { return 5; }
};
} // namespace

FL_TEST_CASE("random operations match a plain table") {
    FL_SUBCASE("inline buckets, few keys") {
        for (int range = 1; range <= 12; ++range) {
            fl::unordered_map<int, int> m;
            compareWithModel<int>(m, range, 2000, static_cast<fl::u32>(range), false);
        }
    }
    FL_SUBCASE("grows onto the heap") {
        fl::unordered_map<int, int> m;
        compareWithModel<int>(m, 300, 6000, 1, false);
    }
    FL_SUBCASE("keys that own memory") {
        fl::unordered_map<fl::string, int> m;
        compareWithModel<fl::string>(m, 24, 4000, 2, false);
    }
    FL_SUBCASE("many inline buckets") {
        fl::unordered_map<int, int, fl::Hash<int>, fl::EqualTo<int>, 32> m;
        compareWithModel<int>(m, 40, 6000, 3, false);
    }
    FL_SUBCASE("every key collides") {
        fl::unordered_map<int, int, SameHash> m;
        compareWithModel<int>(m, 20, 4000, 4, false);
    }
    FL_SUBCASE("load limit of 1") {
        fl::unordered_map<fl::string, int> m;
        m.max_load_factor(1.0f);
        compareWithModel<fl::string>(m, 40, 4000, 8, false);
    }
    FL_SUBCASE("over 1024 buckets") {
        fl::unordered_map<int, int> m(2048);
        compareWithModel<int>(m, 3000, 9000, 5, false);
    }
    FL_SUBCASE("cannot grow") {
        LimitedResource resource(0);
        SmallMap m(&resource);
        compareWithModel<int>(m, 12, 6000, 6, true);
    }
    FL_SUBCASE("runs out of memory while growing") {
        for (int budget = 1; budget <= 6; ++budget) {
            LimitedResource resource(budget);
            SmallMap m(&resource);
            compareWithModel<int>(m, 60, 3000, 7, true);
        }
    }
}

// Cleaning up deleted buckets used to lose entries.
FL_TEST_CASE("many erases and inserts keep every live entry") {
    for (int live = 1; live <= 6; ++live) {
        fl::unordered_map<int, int> m;
        for (int next = 0; next < 200; ++next) {
            if (next >= live) {
                m.erase(next - live);
            }
            FL_REQUIRE(m.insert(next, next + 100).second);
            const int first = next >= live ? next - live + 1 : 0;
            FL_REQUIRE_EQ(m.size(), static_cast<fl::size>(next - first + 1));
            for (int i = first; i <= next; ++i) {
                auto it = m.find(i);
                FL_REQUIRE(it != m.end());
                FL_REQUIRE_EQ((*it).second, i + 100);
            }
        }
    }
}

FL_TEST_CASE("a map can fill every bucket when its load limit is 1") {
    fl::unordered_map<int, int, SameHash> m;
    m.max_load_factor(1.0f);
    for (int i = 0; i < 128; ++i) {
        FL_REQUIRE(m.insert(i, i + 1).second);
    }
    for (int i = 0; i < 128; ++i) {
        FL_REQUIRE(m.find_value(i) != nullptr);
        FL_CHECK_EQ(*m.find_value(i), i + 1);
    }
}

FL_TEST_CASE("cleaning up deleted buckets does not grow the map") {
    fl::unordered_map<int, int> m(64);
    for (int i = 0; i < 40; ++i) {
        m.insert(i, i);
    }
    for (int i = 0; i < 21; ++i) {
        m.erase(i);
    }
    m.max_load_factor(0.0f);
    m.insert(100, 100);
    FL_CHECK_EQ(m.bucket_count(), 64u);
    FL_CHECK_EQ(m.size(), 20u);
}

namespace {
// Adds keys whose value refers to the map's own entry 0, for long enough to
// grow the map, or with `erase_old` to clean up its deleted buckets as well.
template <typename Add>
void checkAliasedValue(bool erase_old, Add add) {
    const fl::string text("a value long enough to live on the heap, not inline");
    fl::unordered_map<int, fl::string> m;
    m.insert(0, text);
    for (int i = 1; i < 100; ++i) {
        FL_REQUIRE(add(m, i, m.at(0)).second);
        FL_REQUIRE_EQ(m.at(i), text);
        FL_REQUIRE_EQ(m.at(0), text);
        if (erase_old && i > 2) {
            m.erase(i - 2);
        }
    }
}
} // namespace

FL_TEST_CASE("a new entry can be a copy of an entry in the same map") {
    using Map = fl::unordered_map<int, fl::string>;
    for (int erase_old = 0; erase_old < 2; ++erase_old) {
        checkAliasedValue(erase_old, [](Map& m, const int& k, const fl::string& v) { return m.insert(k, v); });
        checkAliasedValue(erase_old, [](Map& m, const int& k, const fl::string& v) { return m.try_emplace(k, v); });
        checkAliasedValue(erase_old, [](Map& m, int k, const fl::string& v) { return m.try_emplace(fl::move(k), v); });
    }
}

FL_TEST_CASE("try_emplace works for a type without copy assignment") {
    struct NoCopyAssign {
        int v = 0;
        NoCopyAssign() = default;
        explicit NoCopyAssign(int n) FL_NO_EXCEPT : v(n) {}
        NoCopyAssign(const NoCopyAssign&) = default;
        NoCopyAssign(NoCopyAssign&&) = default;
        NoCopyAssign& operator=(const NoCopyAssign&) = delete;
        NoCopyAssign& operator=(NoCopyAssign&&) = default;
    };
    fl::unordered_map<int, NoCopyAssign> m;
    const NoCopyAssign value(7);
    FL_REQUIRE(m.try_emplace(1, value).second);
    FL_CHECK_EQ(m.at(1).v, 7);
}

FL_TEST_CASE("insert works for a type without a copy constructor") {
    struct NoCopyConstruct {
        int v = 0;
        NoCopyConstruct() = default;
        NoCopyConstruct(const NoCopyConstruct&) = delete;
        NoCopyConstruct(NoCopyConstruct&&) = default;
        NoCopyConstruct& operator=(const NoCopyConstruct&) = default;
        NoCopyConstruct& operator=(NoCopyConstruct&&) = default;
    };
    fl::unordered_map<int, NoCopyConstruct> m;
    NoCopyConstruct value;
    for (int i = 7; i < 9; ++i) {
        value.v = i;
        FL_REQUIRE(m.insert(1, value).first != m.end());
        FL_CHECK_EQ(m.at(1).v, i);
    }
}

namespace {
int gMapMallocBudget = 0;
bool gMapMallocRefused = false;
bool gMapMallocOnlyOne = false;
bool allowMapMalloc(size_t) FL_NO_EXCEPT {
    if (gMapMallocBudget > 0) {
        --gMapMallocBudget;
        return true;
    }
    gMapMallocRefused = true;
    if (gMapMallocOnlyOne) gMapMallocBudget = 1000000;
    return false;
}

// Runs `f` and refuses the allocation after the first `budget` ones, alone or
// with all later ones. Returns whether one was refused.
template <typename F> bool withMallocBudget(int budget, bool only_one, F f) {
    gMapMallocOnlyOne = only_one;
    gMapMallocBudget = budget;
    gMapMallocRefused = false;
    fl::libc_impl::set_malloc_hook(allowMapMalloc);
    f();
    fl::libc_impl::set_malloc_hook(nullptr);
    return gMapMallocRefused;
}

// The map holds exactly the keys 0..n-1 with value key + 1, and can still grow.
void checkMapIntact(SmallMap& m, int n) {
    FL_REQUIRE_EQ(m.size(), static_cast<fl::size>(n));
    int seen = 0;
    for (const auto& kv : m) {
        FL_REQUIRE_EQ(kv.second, kv.first + 1);
        ++seen;
    }
    FL_REQUIRE_EQ(seen, n);
    for (int i = 0; i < n; ++i) {
        FL_REQUIRE(m.contains(i));
    }
    for (int i = n; i < 3000; ++i) {
        FL_REQUIRE(m.insert(i, i + 1).second);
    }
    FL_CHECK_EQ(m.size(), 3000u);
    for (int i = 0; i < 3000; ++i) {
        FL_REQUIRE(m.contains(i));
    }
}
} // namespace

// Above 1024 buckets the map's bitsets live on the heap.
FL_TEST_CASE("a map survives every failing allocation above 1024 buckets #5881") {
    for (bool only_one : {false, true}) {
        int budget = 0;
        for (bool refused = true; refused; ++budget) {
            FL_REQUIRE_LT(budget, 100);
            SmallMap m;
            for (int i = 0; i < 600; ++i) m.insert(i, i + 1);
            FL_REQUIRE_EQ(m.bucket_count(), 1024u);
            int n = 600;
            refused = withMallocBudget(budget, only_one, [&]() {
                while (n < 3000 && m.insert(n, n + 1).second) ++n;
            });
            FL_CHECK_GE(n, 1024);  // the old table is used up first
            checkMapIntact(m, n);
        }
        FL_CHECK_GT(budget, 4);
    }
}

FL_TEST_CASE("map copies above 1024 buckets are whole or empty without memory #5881") {
    SmallMap big;
    for (int i = 0; i < 1500; ++i) big.insert(i, i + 1);
    FL_REQUIRE_GT(big.bucket_count(), 1024u);
    for (bool only_one : {false, true}) {
        int budget = 0;
        for (bool refused = true; refused; ++budget) {
            FL_REQUIRE_LT(budget, 100);
            SmallMap assigned;
            assigned.insert(1, 2);
            refused = withMallocBudget(budget, only_one, [&]() { assigned = big; });
            // One refused allocation can be made up for by a later one.
            FL_CHECK((assigned.size() == 1500u || (refused && assigned.empty())));
            checkMapIntact(assigned, static_cast<int>(assigned.size()));
        }
        FL_CHECK_GT(budget, 3);
        budget = 0;
        for (bool refused = true; refused; ++budget) {
            FL_REQUIRE_LT(budget, 100);
            bool inserted = false, sized_empty = false;
            refused = withMallocBudget(budget, only_one, [&]() {
                SmallMap sized(2048);
                sized.insert(7, 8);
                inserted = sized.size() == 1u && sized.contains(7) && sized.at(7) == 8;
                sized_empty = sized.empty() && !sized.contains(7);
            });
            FL_CHECK((inserted || (refused && sized_empty)));
        }
        budget = 0;
        for (bool refused = true; refused; ++budget) {
            FL_REQUIRE_LT(budget, 100);
            bool copied = false, copy_empty = false;
            refused = withMallocBudget(budget, only_one, [&]() {
                SmallMap copy(big);
                copied = copy == big;
                copy_empty = copy.empty();
            });
            FL_CHECK((copied || (refused && copy_empty)));
        }
    }
}

FL_TEST_CASE("copy assignment that runs out of memory leaves a usable map") {
    SmallMap big;
    for (int i = 0; i < 20; ++i) {
        big.insert(i, i);
    }
    LimitedResource resource(0);
    SmallMap m(&resource);
    m.insert(1, 1);
    m = big;
    FL_CHECK_EQ(m.size(), 0u);
    FL_CHECK_EQ(m.find(1), m.end());
    resource.budget = 1000;
    m = big;
    FL_CHECK_EQ(m, big);
}

FL_TEST_CASE("a moved value is still there when the map refuses it") {
    LimitedResource resource(0);
    fl::unordered_map<int, fl::string> m(&resource);
    const int cap = static_cast<int>(m.bucket_count());
    for (int i = 0; i < cap; ++i) {
        m.insert(i, fl::string("x"));
    }
    fl::string value("not taken");
    FL_CHECK_FALSE(m.insert_or_assign(cap, fl::move(value)).second);
    FL_CHECK_EQ(value, fl::string("not taken"));
}

FL_TEST_CASE("a moved-from map with deleted buckets can be used again") {
    fl::unordered_map<int, int> from;
    for (int i = 0; i < 5; ++i) {
        from.insert(i, i);
    }
    for (int i = 0; i < 4; ++i) {
        from.erase(i);
    }
    fl::unordered_map<int, int> to(fl::move(from));
    FL_REQUIRE_EQ(to.size(), 1u);

    FL_REQUIRE_EQ(from.size(), 0u);
    for (int i = 0; i < 20; ++i) {
        FL_REQUIRE(from.insert(i, i + 1).second);
    }
    FL_REQUIRE_EQ(from.size(), 20u);
    FL_CHECK_LE(from.bucket_count(), 64u);
    for (int i = 0; i < 20; ++i) {
        auto it = from.find(i);
        FL_REQUIRE(it != from.end());
        FL_CHECK_EQ((*it).second, i + 1);
    }
}

FL_TEST_CASE("rehash() - with smaller value cleans tombstones") {
    fl::unordered_map<int, int> m(16);

    // Insert and delete to create tombstones
    for (int i = 0; i < 10; ++i) {
        m.insert(i, i * 10);
    }
    for (int i = 0; i < 5; ++i) {
        m.erase(i);
    }
    FL_REQUIRE_EQ(m.size(), 5u);

    // Rehash with same or smaller value (should clean tombstones)
    m.rehash(8);

    // Elements should still be present
    FL_REQUIRE_EQ(m.size(), 5u);
    for (int i = 5; i < 10; ++i) {
        FL_REQUIRE_EQ(m[i], i * 10);
    }
}

FL_TEST_CASE("rehash() - empty map") {
    fl::unordered_map<int, int> m(8);
    FL_REQUIRE_EQ(m.size(), 0u);
    FL_REQUIRE_EQ(m.bucket_count(), 8u);

    // Rehash empty map
    m.rehash(16);

    FL_REQUIRE_EQ(m.size(), 0u);
    FL_REQUIRE_EQ(m.bucket_count(), 16u);

    // Should still be usable
    m.insert(1, 10);
    FL_REQUIRE_EQ(m.size(), 1u);
    FL_REQUIRE_EQ(m[1], 10);
}

FL_TEST_CASE("reserve() - basic usage") {
    fl::unordered_map<int, int> m(4);
    FL_REQUIRE_EQ(m.bucket_count(), 4u);

    // Reserve space for 20 elements
    // With max_load_factor 0.7, we need at least ceil(20/0.7) = 29 buckets
    // Next power of 2 is 32
    m.reserve(20);

    fl::size buckets = m.bucket_count();
    FL_REQUIRE(buckets >= 29u);  // At least enough for 20 elements

    // Verify we can insert 20 elements without rehash
    fl::size buckets_before = m.bucket_count();
    for (int i = 0; i < 20; ++i) {
        m.insert(i, i * 10);
    }
    FL_REQUIRE_EQ(m.bucket_count(), buckets_before);  // No rehash occurred
    FL_REQUIRE_EQ(m.size(), 20u);
}

FL_TEST_CASE("reserve() - no-op if already large enough") {
    fl::unordered_map<int, int> m(64);
    fl::size buckets_before = m.bucket_count();

    // Reserve for fewer elements than current capacity supports
    m.reserve(10);

    // Bucket count should be unchanged
    FL_REQUIRE_EQ(m.bucket_count(), buckets_before);
}

FL_TEST_CASE("reserve() - with existing elements") {
    fl::unordered_map<int, int> m(8);

    // Insert some elements
    for (int i = 0; i < 5; ++i) {
        m.insert(i, i * 10);
    }
    FL_REQUIRE_EQ(m.size(), 5u);

    // Reserve space for 50 more elements
    m.reserve(50);

    // All existing elements should still be present
    FL_REQUIRE_EQ(m.size(), 5u);
    for (int i = 0; i < 5; ++i) {
        FL_REQUIRE_EQ(m[i], i * 10);
    }

    // Should be able to add more without rehashing
    fl::size buckets_after_reserve = m.bucket_count();
    for (int i = 5; i < 50; ++i) {
        m.insert(i, i * 10);
    }
    FL_REQUIRE_EQ(m.bucket_count(), buckets_after_reserve);
}

FL_TEST_CASE("reserve() - empty map") {
    fl::unordered_map<int, int> m;

    // Reserve on empty map
    m.reserve(100);

    fl::size buckets = m.bucket_count();
    FL_REQUIRE(buckets >= 100);  // Should have enough for 100 elements

    // Still empty
    FL_REQUIRE_EQ(m.size(), 0u);
    FL_REQUIRE(m.empty());
}

FL_TEST_CASE("Hash policy - comprehensive workflow") {
    fl::unordered_map<int, int> m(8, 0.8f);  // 8 buckets, 0.8 max load factor

    // Check initial state
    FL_REQUIRE_EQ(m.bucket_count(), 8u);
    float max_lf = m.max_load_factor();
    FL_REQUIRE(max_lf >= 0.79f);
    FL_REQUIRE(max_lf <= 0.81f);
    FL_REQUIRE_EQ(m.load_factor(), 0.0f);

    // Insert 6 elements (load factor = 6/8 = 0.75, under 0.8)
    for (int i = 0; i < 6; ++i) {
        m.insert(i, i * 10);
    }
    FL_REQUIRE_EQ(m.size(), 6u);
    FL_REQUIRE_EQ(m.bucket_count(), 8u);  // No rehash yet
    float lf = m.load_factor();
    FL_REQUIRE(lf >= 0.74f);
    FL_REQUIRE(lf <= 0.76f);

    // Change max load factor to 0.5 (should stay at current size)
    m.max_load_factor(0.5f);
    max_lf = m.max_load_factor();
    FL_REQUIRE(max_lf >= 0.49f);
    FL_REQUIRE(max_lf <= 0.51f);

    // Reserve for 20 elements
    // With max_load_factor 0.5, need ceil(20/0.5) = 40 buckets
    m.reserve(20);
    FL_REQUIRE(m.bucket_count() >= 40u);
    FL_REQUIRE_EQ(m.size(), 6u);  // Elements preserved

    // Verify all elements still accessible
    for (int i = 0; i < 6; ++i) {
        FL_REQUIRE_EQ(m[i], i * 10);
    }

    // Load factor should be much lower now
    lf = m.load_factor();
    FL_REQUIRE(lf < 0.2f);  // 6 elements in 40+ buckets
}

// Phase 7: Iterator Lifetime Tests

FL_TEST_CASE("Iterator operator*() returns reference to map data, not temporary") {
    // Regression test: Iterator must return reference to data in the map,
    // not a temporary copy. This ensures pointers to dereferenced iterators
    // remain valid as long as the map is alive.

    fl::unordered_map<fl::string, int> map;
    map.insert("one", 1);
    map.insert("two", 2);
    map.insert("three", 3);

    // Store pointer to the first key-value pair
    const fl::pair<const fl::string, int>* ptr = nullptr;

    for (const auto& kv : map) {
        // kv should be a reference to data in the map, not a temporary
        // Taking its address should be safe as long as map is alive
        ptr = &kv;
        break;  // Just grab the first one
    }

    // Access the pointer after the loop (map is still alive)
    // This should work correctly without ASAN errors
    FL_REQUIRE(ptr != nullptr);
    FL_REQUIRE(!ptr->first.empty());  // key is valid
    FL_REQUIRE(ptr->second >= 1);     // value is valid
    FL_REQUIRE(ptr->second <= 3);     // value is in range
}


} // FL_TEST_FILE
