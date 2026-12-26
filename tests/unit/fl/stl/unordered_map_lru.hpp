// test.cpp
// g++ --std=c++11 test.cpp -o test && ./test


#include "fl/stl/shared_ptr.h"
#include "fl/stl/unordered_map_lru.h"
#include "fl/stl/new.h"
#include "test.h"
#include "fl/stl/move.h"
#include "fl/stl/string.h"


FL_TEST_CASE("Test HashMapLRU") {
    FL_SUBCASE("Basic operations") {
        fl::HashMapLru<int, int> lru(3);
        
        // Test empty state
        FL_CHECK(lru.empty());
        FL_CHECK(lru.size() == 0);
        FL_CHECK(lru.capacity() == 3);
        FL_CHECK(lru.find_value(1) == nullptr);
        
        // Test insertion
        lru.insert(1, 100);
        FL_CHECK(!lru.empty());
        FL_CHECK(lru.size() == 1);
        FL_CHECK(*lru.find_value(1) == 100);
        
        // Test operator[]
        lru[2] = 200;
        FL_CHECK(lru.size() == 2);
        FL_CHECK(*lru.find_value(2) == 200);
        
        // Test update
        lru[1] = 150;
        FL_CHECK(lru.size() == 2);
        FL_CHECK(*lru.find_value(1) == 150);
        
        // Test removal
        FL_CHECK(lru.remove(1));
        FL_CHECK(lru.size() == 1);
        FL_CHECK(lru.find_value(1) == nullptr);
        FL_CHECK(!lru.remove(1)); // Already removed
        
        // Test clear
        lru.clear();
        FL_CHECK(lru.empty());
        FL_CHECK(lru.size() == 0);
    }
    
    FL_SUBCASE("LRU eviction") {
        fl::HashMapLru<int, int> lru(3);
        
        // Fill the cache
        lru.insert(1, 100);
        lru.insert(2, 200);
        lru.insert(3, 300);
        FL_CHECK(lru.size() == 3);
        
        // Access key 1 to make it most recently used
        FL_CHECK(*lru.find_value(1) == 100);
        
        // Insert a new key, should evict key 2 (least recently used)
        lru.insert(4, 400);
        FL_CHECK(lru.size() == 3);
        FL_CHECK(lru.find_value(2) == nullptr); // Key 2 should be evicted
        FL_CHECK(*lru.find_value(1) == 100);
        FL_CHECK(*lru.find_value(3) == 300);
        FL_CHECK(*lru.find_value(4) == 400);
        
        // Access key 3, then insert new key
        FL_CHECK(*lru.find_value(3) == 300);
        lru.insert(5, 500);
        FL_CHECK(lru.size() == 3);
        FL_CHECK(lru.find_value(1) == nullptr); // Key 1 should be evicted
        FL_CHECK(*lru.find_value(3) == 300);
        FL_CHECK(*lru.find_value(4) == 400);
        FL_CHECK(*lru.find_value(5) == 500);
    }
    
    FL_SUBCASE("Operator[] LRU behavior") {
        fl::HashMapLru<int, int> lru(3);
        
        // Fill the cache using operator[]
        lru[1] = 100;
        lru[2] = 200;
        lru[3] = 300;
        
        // Access key 1 to make it most recently used
        int val = lru[1];
        FL_CHECK(val == 100);
        
        // Insert a new key, should evict key 2
        lru[4] = 400;
        FL_CHECK(lru.size() == 3);
        FL_CHECK(lru.find_value(2) == nullptr);
        FL_CHECK(*lru.find_value(1) == 100);
        FL_CHECK(*lru.find_value(3) == 300);
        FL_CHECK(*lru.find_value(4) == 400);
    }
    
    FL_SUBCASE("Edge cases") {
        // Test with capacity 1
        fl::HashMapLru<int, int> tiny_lru(1);
        tiny_lru.insert(1, 100);
        FL_CHECK(*tiny_lru.find_value(1) == 100);
        
        tiny_lru.insert(2, 200);
        FL_CHECK(tiny_lru.size() == 1);
        FL_CHECK(tiny_lru.find_value(1) == nullptr);
        FL_CHECK(*tiny_lru.find_value(2) == 200);
        
        // Test with string keys
        fl::HashMapLru<fl::string, int> str_lru(2);
        str_lru.insert("one", 1);
        str_lru.insert("two", 2);
        FL_CHECK(*str_lru.find_value("one") == 1);
        FL_CHECK(*str_lru.find_value("two") == 2);
        
        // This should evict "one" since it's least recently used
        str_lru.insert("three", 3);
        FL_CHECK(str_lru.find_value("one") == nullptr);
        FL_CHECK(*str_lru.find_value("two") == 2);
        FL_CHECK(*str_lru.find_value("three") == 3);
    }
    
    FL_SUBCASE("Update existing key") {
        fl::HashMapLru<int, int> lru(3);
        
        // Fill the cache
        lru.insert(1, 100);
        lru.insert(2, 200);
        lru.insert(3, 300);
        
        // Update an existing key
        lru.insert(2, 250);
        FL_CHECK(lru.size() == 3);
        FL_CHECK(*lru.find_value(1) == 100);
        FL_CHECK(*lru.find_value(2) == 250);
        FL_CHECK(*lru.find_value(3) == 300);
        
        // Insert a new key, should evict key 1 (least recently used)
        lru.insert(4, 400);
        FL_CHECK(lru.size() == 3);
        FL_CHECK(lru.find_value(1) == nullptr);
        FL_CHECK(*lru.find_value(2) == 250);
        FL_CHECK(*lru.find_value(3) == 300);
        FL_CHECK(*lru.find_value(4) == 400);
    }
}

FL_TEST_CASE("HashMapLru keeps the newest keys through many evictions") {
    for (int max = 1; max <= 10; ++max) {
        fl::HashMapLru<int, int> lru(max);
        for (int next = 0; next < 300; ++next) {
            lru[next] = next + 100;
            const int first = next >= max ? next - max + 1 : 0;
            FL_REQUIRE_EQ(lru.size(), static_cast<fl::size>(next - first + 1));
            for (int i = first; i <= next; ++i) {
                const int* v = static_cast<const fl::HashMapLru<int, int>&>(lru).find_value(i);
                FL_REQUIRE(v != nullptr);
                FL_REQUIRE_EQ(*v, i + 100);
            }
        }
    }
}

FL_TEST_CASE("HashMapLru::setMaxSize grows and shrinks") {
    fl::HashMapLru<int, int> lru(3);
    for (int i = 0; i < 3; ++i) {
        lru[i] = i;
    }
    lru.setMaxSize(5);  // used to loop forever
    lru[3] = 3;
    lru[4] = 4;
    FL_CHECK_EQ(lru.size(), 5u);

    lru.setMaxSize(2);
    FL_CHECK_EQ(lru.size(), 2u);
    FL_CHECK(lru.find_value(3) != nullptr);
    FL_CHECK(lru.find_value(4) != nullptr);
}

FL_TEST_CASE("HashMapLru evicts the entry that was not used last") {
    fl::HashMapLru<int, int> lru(2);
    lru.insert(0, 10);
    lru.insert(1, 11);
    lru.find_value(0);
    lru.setMaxSize(1);
    FL_CHECK(lru.find_value(0) != nullptr);
    FL_CHECK(lru.find_value(1) == nullptr);
}

FL_TEST_CASE("HashMapLru can replace an entry by a copy of itself") {
    fl::HashMapLru<int, fl::string> lru(1);
    lru.insert(0, fl::string("text"));
    lru.insert(1, *lru.find_value(0));
    FL_REQUIRE(lru.find_value(1) != nullptr);
    FL_CHECK_EQ(*lru.find_value(1), fl::string("text"));
}

FL_TEST_CASE("HashMapLru takes keys that refer to its own values") {
    fl::HashMapLru<int, int> lru(1);
    lru.insert(1, 7);
    lru.insert(*lru.find_value(1), 20);
    FL_REQUIRE(lru.find_value(7) != nullptr);
    FL_CHECK_EQ(*lru.find_value(7), 20);
    lru[*lru.find_value(7)] = 30;
    FL_REQUIRE(lru.find_value(20) != nullptr);
    FL_CHECK_EQ(*lru.find_value(20), 30);
    lru.insert(20, 20);
    FL_CHECK(lru.remove(*lru.find_value(20)));
    FL_CHECK(lru.empty());
}

namespace {
struct LruAssignOnlyKey {
    int k = 0;
    LruAssignOnlyKey() = default;
    LruAssignOnlyKey(const LruAssignOnlyKey&) = delete;
    LruAssignOnlyKey(LruAssignOnlyKey&&) = default;
    LruAssignOnlyKey& operator=(const LruAssignOnlyKey&) = default;
    LruAssignOnlyKey& operator=(LruAssignOnlyKey&&) = default;
    bool operator==(const LruAssignOnlyKey& o) const FL_NO_EXCEPT { return k == o.k; }
};
struct LruAssignOnlyKeyHash {
    fl::u32 operator()(const LruAssignOnlyKey& key) const FL_NO_EXCEPT {
        return static_cast<fl::u32>(key.k);
    }
};
} // namespace

FL_TEST_CASE("HashMapLru works for a key without a copy constructor") {
    fl::HashMapLru<LruAssignOnlyKey, int, LruAssignOnlyKeyHash> lru(1);
    LruAssignOnlyKey key;
    lru.insert(key, 5);
    key.k = 1;
    lru[key] = 6;
    FL_CHECK_EQ(lru.size(), 1u);
    FL_REQUIRE(lru.find_value(key) != nullptr);
    FL_CHECK_EQ(*lru.find_value(key), 6);
}

FL_TEST_CASE("HashMapLru frees a value when it evicts or removes it") {
    fl::HashMapLru<int, fl::shared_ptr<int>> lru(2);
    fl::shared_ptr<int> evicted = fl::make_shared<int>(1);
    fl::shared_ptr<int> removed = fl::make_shared<int>(2);
    lru.insert(1, evicted);
    lru.insert(2, removed);
    lru.insert(3, fl::make_shared<int>(3)); // evicts 1
    FL_CHECK_EQ(evicted.use_count(), 1);
    FL_CHECK(lru.remove(2));
    FL_CHECK_EQ(removed.use_count(), 1);
    FL_CHECK_FALSE(lru.remove(2));
}

FL_TEST_CASE("HashMapLru can insert a copy of the value that it evicts") {
    fl::HashMapLru<int, fl::shared_ptr<int>> lru(2);
    lru.insert(1, fl::make_shared<int>(1));
    lru.insert(2, fl::make_shared<int>(2));
    const fl::shared_ptr<int> &oldest = *lru.find_value(1);
    lru.find_value(2);
    lru.insert(3, oldest);
    FL_REQUIRE(lru.find_value(3) && *lru.find_value(3));
    FL_CHECK_EQ(**lru.find_value(3), 1);
}

namespace {
struct InsertsWhenFreed;
using ReentrantLru = fl::HashMapLru<int, fl::shared_ptr<InsertsWhenFreed>>;
struct InsertsWhenFreed {
    ReentrantLru *lru = nullptr;
    int key = 0;
    ~InsertsWhenFreed() {
        if (lru) {
            lru->insert(key, fl::make_shared<InsertsWhenFreed>());
        }
    }
};
} // namespace

FL_TEST_CASE("HashMapLru stays within its size when an evicted value inserts") {
    for (const bool useIndex : {false, true}) {
        FL_CAPTURE(useIndex);
        ReentrantLru lru(2);
        auto value = fl::make_shared<InsertsWhenFreed>();
        value->lru = &lru;
        value->key = 9;
        lru.insert(1, value);
        lru.insert(2, fl::make_shared<InsertsWhenFreed>());
        value.reset();
        // Evicts 1, whose destructor inserts 9, which evicts 2.
        if (useIndex) {
            lru[3] = fl::make_shared<InsertsWhenFreed>();
        } else {
            lru.insert(3, fl::make_shared<InsertsWhenFreed>());
        }
        FL_CHECK_EQ(lru.size(), 2u);
        FL_REQUIRE(lru.find_value(3) != nullptr);
        FL_CHECK(*lru.find_value(3) != nullptr);
        FL_CHECK(lru.find_value(9) != nullptr);
    }
}
