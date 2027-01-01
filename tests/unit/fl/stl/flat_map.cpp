#include "test.h"
#include "fl/stl/static_assert.h"
#include "fl/stl/map.h"
#include "fl/stl/unordered_map.h"
#include "fl/stl/unordered_map_lru.h"
#include "fl/stl/unordered_map_small.h"
#include "fl/stl/unordered_set.h"
#include "fl/stl/flat_map.h"
#include "fl/stl/malloc.h"

FL_TEST_CASE("flat_map: basic construction") {
    fl::flat_map<int, int> m;
    FL_CHECK_TRUE(m.empty());
    FL_CHECK_EQ(m.size(), 0);
}

FL_TEST_CASE("flat_map: insert and find") {
    fl::flat_map<int, fl::string> m;

    auto result = m.insert({1, "one"});
    FL_CHECK_TRUE(result.second);
    FL_CHECK_EQ(result.first->first, 1);
    FL_CHECK_EQ(result.first->second, fl::string("one"));

    FL_CHECK_EQ(m.size(), 1);
    FL_CHECK_FALSE(m.empty());
}

FL_TEST_CASE("flat_map: insert duplicate") {
    fl::flat_map<int, int> m;

    auto result1 = m.insert({5, 10});
    FL_CHECK_TRUE(result1.second);

    auto result2 = m.insert({5, 20});
    FL_CHECK_FALSE(result2.second);
    FL_CHECK_EQ(result2.first->second, 10);  // Value unchanged
    FL_CHECK_EQ(m.size(), 1);
}

FL_TEST_CASE("flat_map: find existing key") {
    fl::flat_map<int, int> m;
    m.insert({1, 100});
    m.insert({2, 200});

    auto it = m.find(1);
    FL_CHECK_NE(it, m.end());
    FL_CHECK_EQ(it->second, 100);
}

FL_TEST_CASE("flat_map: find non-existent key") {
    fl::flat_map<int, int> m;
    m.insert({1, 100});

    auto it = m.find(999);
    FL_CHECK_EQ(it, m.end());
}

FL_TEST_CASE("flat_map: operator[]") {
    fl::flat_map<int, int> m;
    m[5] = 50;

    FL_CHECK_EQ(m[5], 50);
    FL_CHECK_EQ(m.size(), 1);
}

FL_TEST_CASE("flat_map: operator[] with new key") {
    fl::flat_map<int, int> m;
    int& ref = m[10];
    ref = 100;

    FL_CHECK_EQ(m[10], 100);
    FL_CHECK_EQ(m.size(), 1);
}

FL_TEST_CASE("flat_map: at() method") {
    fl::flat_map<int, int> m;
    m.insert({5, 50});

    FL_CHECK_EQ(m.at(5), 50);
}

FL_TEST_CASE("flat_map: multiple insertions maintain order") {
    fl::flat_map<int, int> m;
    m.insert({3, 30});
    m.insert({1, 10});
    m.insert({2, 20});
    m.insert({5, 50});
    m.insert({4, 40});

    FL_CHECK_EQ(m.size(), 5);

    // Check sorted order via iteration
    int expected_keys[] = {1, 2, 3, 4, 5};
    int i = 0;
    for (auto it = m.begin(); it != m.end(); ++it) {
        FL_CHECK_EQ(it->first, expected_keys[i]);
        FL_CHECK_EQ(it->second, it->first * 10);
        i++;
    }
}

FL_TEST_CASE("flat_map: erase by iterator") {
    fl::flat_map<int, int> m;
    m.insert({1, 10});
    m.insert({2, 20});
    m.insert({3, 30});

    auto it = m.find(2);
    m.erase(it);

    FL_CHECK_EQ(m.size(), 2);
    FL_CHECK_EQ(m.find(2), m.end());
    FL_CHECK_NE(m.find(1), m.end());
    FL_CHECK_NE(m.find(3), m.end());
}

FL_TEST_CASE("flat_map: erase by key") {
    fl::flat_map<int, int> m;
    m.insert({1, 10});
    m.insert({2, 20});
    m.insert({3, 30});

    int erase_count = m.erase(2);

    FL_CHECK_EQ(erase_count, 1);
    FL_CHECK_EQ(m.size(), 2);
    FL_CHECK_EQ(m.find(2), m.end());
}

FL_TEST_CASE("flat_map: erase non-existent key") {
    fl::flat_map<int, int> m;
    m.insert({1, 10});

    int erase_count = m.erase(999);
    FL_CHECK_EQ(erase_count, 0);
    FL_CHECK_EQ(m.size(), 1);
}

FL_TEST_CASE("flat_map: clear") {
    fl::flat_map<int, int> m;
    m.insert({1, 10});
    m.insert({2, 20});

    m.clear();

    FL_CHECK_TRUE(m.empty());
    FL_CHECK_EQ(m.size(), 0);
}

FL_TEST_CASE("flat_map: count") {
    fl::flat_map<int, int> m;
    m.insert({1, 10});

    FL_CHECK_EQ(m.count(1), 1);
    FL_CHECK_EQ(m.count(999), 0);
}

FL_TEST_CASE("flat_map: contains") {
    fl::flat_map<int, int> m;
    m.insert({1, 10});

    FL_CHECK_TRUE(m.contains(1));
    FL_CHECK_FALSE(m.contains(999));
}

FL_TEST_CASE("flat_map: lower_bound") {
    fl::flat_map<int, int> m;
    m.insert({1, 10});
    m.insert({3, 30});
    m.insert({5, 50});

    auto it = m.lower_bound(3);
    FL_CHECK_NE(it, m.end());
    FL_CHECK_EQ(it->first, 3);

    auto it2 = m.lower_bound(2);
    FL_CHECK_NE(it2, m.end());
    FL_CHECK_EQ(it2->first, 3);

    auto it3 = m.lower_bound(6);
    FL_CHECK_EQ(it3, m.end());
}

FL_TEST_CASE("flat_map: upper_bound") {
    fl::flat_map<int, int> m;
    m.insert({1, 10});
    m.insert({3, 30});
    m.insert({5, 50});

    auto it = m.upper_bound(3);
    FL_CHECK_NE(it, m.end());
    FL_CHECK_EQ(it->first, 5);

    auto it2 = m.upper_bound(5);
    FL_CHECK_EQ(it2, m.end());
}

FL_TEST_CASE("flat_map: equal_range") {
    fl::flat_map<int, int> m;
    m.insert({1, 10});
    m.insert({3, 30});
    m.insert({5, 50});

    auto range = m.equal_range(3);
    FL_CHECK_EQ(range.first->first, 3);
    FL_CHECK_EQ(range.second->first, 5);
}

FL_TEST_CASE("flat_map: reverse iteration") {
    fl::flat_map<int, int> m;
    m.insert({1, 10});
    m.insert({2, 20});
    m.insert({3, 30});

    int expected[] = {3, 2, 1};
    int i = 0;
    for (auto it = m.rbegin(); it != m.rend(); ++it) {
        FL_CHECK_EQ(it->first, expected[i]);
        i++;
    }
}

FL_TEST_CASE("flat_map: get with default") {
    fl::flat_map<int, int> m;
    m.insert({1, 100});

    FL_CHECK_EQ(m.get(1, -1), 100);
    FL_CHECK_EQ(m.get(999, -1), -1);
}

FL_TEST_CASE("flat_map: get with out parameter") {
    fl::flat_map<int, int> m;
    m.insert({1, 100});

    int value = -1;
    bool found = m.get(1, &value);
    FL_CHECK_TRUE(found);
    FL_CHECK_EQ(value, 100);

    found = m.get(999, &value);
    FL_CHECK_FALSE(found);
}

FL_TEST_CASE("flat_map: insert_or_update - insert new") {
    fl::flat_map<int, int> m;

    auto result = m.insert_or_update(1, 100);
    FL_CHECK_TRUE(result.second);
    FL_CHECK_EQ(result.first->second, 100);
    FL_CHECK_EQ(m.size(), 1);
}

FL_TEST_CASE("flat_map: insert_or_update - update existing") {
    fl::flat_map<int, int> m;
    m.insert({1, 100});

    auto result = m.insert_or_update(1, 200);
    FL_CHECK_FALSE(result.second);
    FL_CHECK_EQ(result.first->second, 200);
    FL_CHECK_EQ(m.size(), 1);
}

FL_TEST_CASE("flat_map: move semantics") {
    fl::flat_map<int, fl::string> m1;
    m1.insert({1, "one"});
    m1.insert({2, "two"});

    fl::flat_map<int, fl::string> m2 = fl::move(m1);

    FL_CHECK_EQ(m2.size(), 2);
    FL_CHECK_NE(m2.find(1), m2.end());
}

FL_TEST_CASE("flat_map: copy semantics") {
    fl::flat_map<int, int> m1;
    m1.insert({1, 10});
    m1.insert({2, 20});

    fl::flat_map<int, int> m2 = m1;

    FL_CHECK_EQ(m1.size(), 2);
    FL_CHECK_EQ(m2.size(), 2);
    FL_CHECK_EQ(m2[1], 10);
}

FL_TEST_CASE("flat_map: swap") {
    fl::flat_map<int, int> m1;
    m1.insert({1, 10});
    m1.insert({2, 20});

    fl::flat_map<int, int> m2;
    m2.insert({5, 50});

    m1.swap(m2);

    FL_CHECK_EQ(m1.size(), 1);
    FL_CHECK_EQ(m1[5], 50);
    FL_CHECK_EQ(m2.size(), 2);
    FL_CHECK_EQ(m2[1], 10);
}

FL_TEST_CASE("flat_map: equality comparison") {
    fl::flat_map<int, int> m1;
    m1.insert({1, 10});
    m1.insert({2, 20});

    fl::flat_map<int, int> m2;
    m2.insert({1, 10});
    m2.insert({2, 20});

    fl::flat_map<int, int> m3;
    m3.insert({1, 10});

    FL_CHECK_EQ(m1, m2);
    FL_CHECK_NE(m1, m3);
}

FL_TEST_CASE("flat_map: less-than comparison") {
    fl::flat_map<int, int> m1;
    m1.insert({1, 10});

    fl::flat_map<int, int> m2;
    m2.insert({2, 20});

    FL_CHECK_TRUE(m1 < m2);
    FL_CHECK_FALSE(m2 < m1);
}

FL_TEST_CASE("flat_map: emplace") {
    fl::flat_map<int, fl::string> m;

    auto result = m.emplace(1, "one");
    FL_CHECK_TRUE(result.second);
    FL_CHECK_EQ(result.first->second, fl::string("one"));
    FL_CHECK_EQ(m.size(), 1);
}

FL_TEST_CASE("flat_map: erase range") {
    fl::flat_map<int, int> m;
    m.insert({1, 10});
    m.insert({2, 20});
    m.insert({3, 30});
    m.insert({4, 40});

    auto it_start = m.find(2);
    auto it_end = m.find(4);
    m.erase(it_start, it_end);

    FL_CHECK_EQ(m.size(), 2);
    FL_CHECK_NE(m.find(1), m.end());
    FL_CHECK_EQ(m.find(2), m.end());
    FL_CHECK_EQ(m.find(3), m.end());
    FL_CHECK_NE(m.find(4), m.end());
}

FL_TEST_CASE("flat_map: erase returns immediate successor") {
    FL_SUBCASE("iterator overload") {
        fl::flat_map<int, int> m;
        m.insert({1, 10});
        m.insert({2, 20});
        m.insert({3, 30});
        auto first = m.erase(m.begin());
        FL_CHECK_EQ(first->first, 2);

        m.insert({1, 10});
        auto middle = m.erase(m.begin() + 1);
        FL_CHECK_EQ(middle->first, 3);

        auto last = m.erase(m.end() - 1);
        FL_CHECK_EQ(last, m.end());
    }

    FL_SUBCASE("const_iterator overload") {
        fl::flat_map<int, int> m;
        m.insert({1, 10});
        m.insert({2, 20});
        m.insert({3, 30});
        auto first = m.erase(m.cbegin());
        FL_CHECK_EQ(first->first, 2);

        m.insert({1, 10});
        auto middle = m.erase(m.cbegin() + 1);
        FL_CHECK_EQ(middle->first, 3);

        auto last = m.erase(m.cend() - 1);
        FL_CHECK_EQ(last, m.end());
    }
}

FL_TEST_CASE("flat_map: reserve") {
    fl::flat_map<int, int> m;
    m.reserve(100);

    FL_CHECK_GE(m.capacity(), 100u);
}

FL_TEST_CASE("flat_map: with string keys") {
    fl::flat_map<fl::string, int> m;
    m.insert({"apple", 1});
    m.insert({"banana", 2});
    m.insert({"cherry", 3});

    FL_CHECK_EQ(m.size(), 3);
    FL_CHECK_EQ(m.find("banana")->second, 2);

    // Check ordering is alphabetical
    auto it = m.begin();
    FL_CHECK_EQ(it->first, fl::string("apple"));
    ++it;
    FL_CHECK_EQ(it->first, fl::string("banana"));
    ++it;
    FL_CHECK_EQ(it->first, fl::string("cherry"));
}

FL_TEST_CASE("flat_map: large number of insertions") {
    fl::flat_map<int, int> m;

    // Insert 100 items
    for (int i = 0; i < 100; i++) {
        m.insert({i, i * 10});
    }

    FL_CHECK_EQ(m.size(), 100);

    // Verify all items are there
    for (int i = 0; i < 100; i++) {
        auto it = m.find(i);
        FL_CHECK_NE(it, m.end());
        FL_CHECK_EQ(it->second, i * 10);
    }
}

FL_TEST_CASE("flat_map: const_iterator") {
    fl::flat_map<int, int> m;
    m.insert({1, 10});
    m.insert({2, 20});

    const fl::flat_map<int, int>& cm = m;
    auto it = cm.find(1);
    FL_CHECK_NE(it, cm.end());
    FL_CHECK_EQ(it->second, 10);
}

FL_TEST_CASE("flat_map: cbegin/cend") {
    fl::flat_map<int, int> m;
    m.insert({1, 10});

    auto it = m.cbegin();
    FL_CHECK_NE(it, m.cend());
    FL_CHECK_EQ(it->first, 1);
}

namespace {
struct Transfer {
    int value;
    Transfer() FL_NO_EXCEPT : value(0) {}
    explicit Transfer(int n) FL_NO_EXCEPT : value(n) {}
    Transfer(const Transfer &) = delete;
    Transfer &operator=(const Transfer &) = delete;
    Transfer(Transfer &&other) FL_NO_EXCEPT : value(other.value) { other.value = -1; }
    Transfer &operator=(Transfer &&other) FL_NO_EXCEPT {
        value = other.value;
        other.value = -1;
        return *this;
    }
};

struct CopiesOnly {
    CopiesOnly(const CopiesOnly &) FL_NO_EXCEPT {}
    CopiesOnly &operator=(const CopiesOnly &) FL_NO_EXCEPT { return *this; }
};

template<class Map, class U>
auto accepts_write(int) -> decltype(fl::declval<Map&>().try_set(1, fl::declval<U>()), fl::true_type{});
template<class, class> fl::false_type accepts_write(...);

template<class Map> void check_transfer(Map &m) {
    FL_STATIC_ASSERT((!decltype(accepts_write<Map, Transfer&>(0))::value), "no implicit copy");
    FL_STATIC_ASSERT((!decltype(accepts_write<Map, const Transfer&&>(0))::value), "no const move");
    Transfer original(23);
    FL_REQUIRE(m.try_set(1, fl::move(original)));
    FL_CHECK_EQ(original.value, -1);
    FL_REQUIRE(m.try_set(1, Transfer(45)));
    FL_CHECK_EQ(m.size(), 1u);
    FL_REQUIRE(m.find(1) != m.end());
    FL_CHECK_EQ(m.find(1)->second.value, 45);
    FL_REQUIRE(m.try_set(1, fl::move(m.find(1)->second)));
    FL_CHECK_EQ(m.find(1)->second.value, 45);
    for (int i = 2; i < 40; ++i) {
        FL_REQUIRE(m.try_set(i, Transfer(i)));
    }
    FL_CHECK_EQ(m.find(1)->second.value, 45);
}

struct WriteBudget : fl::memory_resource {
    int calls = 0;
    bool deny = false;
    void *do_allocate(fl::size bytes) FL_NO_EXCEPT override {
        ++calls;
        return deny ? nullptr : fl::default_memory_resource()->allocate(bytes);
    }
    void do_deallocate(void *p, fl::size n) FL_NO_EXCEPT override {
        fl::default_memory_resource()->deallocate(p, n);
    }
};
} // namespace

FL_TEST_CASE("checked associative transfer") {
    using Strings = fl::flat_map<int, fl::string>;
    using Copies = fl::flat_map<int, CopiesOnly>;
    FL_STATIC_ASSERT((!decltype(accepts_write<Strings, const char*>(0))::value), "no hidden conversion");
    FL_STATIC_ASSERT((!decltype(accepts_write<Copies, CopiesOnly&&>(0))::value), "no copy fallback");
    fl::flat_map<int, Transfer> flat;
    fl::map<int, Transfer> tree;
    fl::unordered_map<int, Transfer> hash;
    fl::unordered_map_small<int, Transfer> small;
    check_transfer(flat);
    check_transfer(tree);
    check_transfer(hash);
    check_transfer(small);
    fl::HashMapLru<int, Transfer> lru(1);
    FL_REQUIRE(lru.try_set(1, Transfer(3)));
    FL_REQUIRE(lru.try_set(2, Transfer(4)));
    FL_CHECK_FALSE(lru.find_value(1));
    FL_REQUIRE(lru.find_value(2));
    FL_CHECK_EQ(lru.find_value(2)->value, 4);
}

FL_TEST_CASE("checked flat map transfer preserves input and recovers after refusal") {
    WriteBudget budget;
    fl::flat_map<int, Transfer> m(&budget);
    FL_REQUIRE(m.try_set(0, Transfer(42)));
    while (!m.full()) {
        FL_REQUIRE(m.try_set(static_cast<int>(m.size()), Transfer(11)));
    }
    budget.deny = true;
    int before = budget.calls;
    FL_REQUIRE(m.try_set(0, Transfer(55)));
    FL_CHECK_EQ(budget.calls, before);
    Transfer pending(8);
    FL_CHECK_FALSE(m.try_set(-1, fl::move(pending)));
    FL_CHECK_EQ(pending.value, 8);
    FL_CHECK_EQ(m.find(0)->second.value, 55);
    budget.deny = false;
    FL_REQUIRE(m.try_set(-1, fl::move(pending)));
    FL_CHECK_EQ(m.find(-1)->second.value, 8);
}

FL_TEST_CASE("checked writes preserve aliases across growth") {
    fl::flat_map<int, Transfer> flat;
    FL_REQUIRE(flat.try_set(0, Transfer(42)));
    while (!flat.full()) {
        FL_REQUIRE(flat.try_set(static_cast<int>(flat.size()), Transfer(11)));
    }
    FL_REQUIRE(flat.try_set(-1, fl::move(flat.find(0)->second)));
    FL_CHECK_EQ(flat.find(-1)->second.value, 42);

    fl::HashMapLru<int, Transfer> lru(100);
    FL_REQUIRE(lru.try_set(0, Transfer(42)));
    for (int i = 1; i < 40; ++i) {
        auto *previous = lru.find_value(i - 1);
        FL_REQUIRE(previous);
        FL_REQUIRE(lru.try_set(i, fl::move(*previous)));
        FL_REQUIRE(lru.find_value(i));
        FL_CHECK_EQ(lru.find_value(i)->value, 42);
    }
}

FL_TEST_CASE("checked map slot refusal and set membership") {
    WriteBudget budget;
    fl::flat_map<int, int> states(&budget);
    FL_REQUIRE(states.try_set(0, 42));
    while (!states.full()) {
        FL_REQUIRE(states.try_set(static_cast<int>(states.size()), 11));
    }
    budget.deny = true;
    FL_CHECK_FALSE(states.get_or_insert_default(-1));
    FL_CHECK_EQ(states.find(-1), states.end());
    FL_REQUIRE(states.get_or_insert_default(0));
    FL_CHECK_EQ(*states.get_or_insert_default(0), 42);
    budget.deny = false;
    FL_REQUIRE(states.get_or_insert_default(-1));
    FL_CHECK_EQ(*states.get_or_insert_default(-1), 0);

    fl::unordered_set<int> members(&budget);
    FL_REQUIRE(members.insert(0));
    FL_CHECK_FALSE(members.emplace(0));
    FL_CHECK_TRUE(members.contains(0));
    budget.deny = true;
    int key = 1;
    while (key < 256 && members.insert(key)) ++key;
    FL_REQUIRE(key < 256);
    FL_CHECK_FALSE(members.contains(key));
    FL_CHECK_TRUE(members.contains(0));
    budget.deny = false;
    FL_REQUIRE(members.emplace(key));
    FL_CHECK_TRUE(members.contains(key));
}

FL_TEST_CASE("recursive checked map compiles without an embedded fallback") {
    struct Node { fl::flat_map<int, Node> children; };
    Node root;
    FL_REQUIRE(root.children.try_set(1, Node{}));
    FL_CHECK_EQ(root.children.size(), 1u);
}

namespace {
bool refuseEveryMalloc(size_t) FL_NO_EXCEPT { return false; }

// Fill until a write is refused, then prove that nothing already stored changed
// and that the same input is accepted once memory is back. `deny` switches the
// forced allocation failure on and off.
template <class Map, class Find, class Deny>
void check_refusal_keeps_entries(Map &m, Find find, Deny deny) {
    FL_REQUIRE(m.try_set(0, Transfer(100)));
    Transfer pending;
    int key = 1;
    bool refused = false;
    deny(true);
    for (; key < 512 && !refused; ++key) {
        pending = Transfer(100 + key);
        refused = !m.try_set(key, fl::move(pending));
    }
    --key;  // the refused key
    const fl::size size = m.size();
    // Replacement needs no memory, so it still works.
    const bool replaced = m.try_set(0, Transfer(7));
    deny(false);
    FL_REQUIRE(refused);
    FL_CHECK_TRUE(replaced);
    FL_CHECK_EQ(pending.value, 100 + key);  // refused input is not consumed
    FL_CHECK_EQ(size, static_cast<fl::size>(key));
    FL_CHECK_EQ(m.size(), size);
    FL_CHECK_FALSE(find(key));
    FL_REQUIRE(find(0));
    FL_CHECK_EQ(find(0)->value, 7);
    for (int i = 1; i < key; ++i) {
        FL_REQUIRE(find(i));
        FL_CHECK_EQ(find(i)->value, 100 + i);
    }
    FL_REQUIRE(m.try_set(key, fl::move(pending)));
    FL_REQUIRE(find(key));
    FL_CHECK_EQ(find(key)->value, 100 + key);
}

template <class Map> void self_move(Map &m) {
    Map &alias = m;
    m = fl::move(alias);
}
} // namespace

FL_TEST_CASE("refused try_set keeps existing fl::map entries #5945") {
    fl::map<int, Transfer> m;
    check_refusal_keeps_entries(
        m,
        [&](int k) -> Transfer * {
            auto it = m.find(k);
            return it == m.end() ? nullptr : &it->second;
        },
        [](bool on) {
            fl::libc_impl::set_malloc_hook(on ? refuseEveryMalloc : nullptr);
        });
}

FL_TEST_CASE("refused try_set keeps existing fl::unordered_map entries #5945") {
    WriteBudget budget;
    fl::unordered_map<int, Transfer> m(&budget);
    check_refusal_keeps_entries(
        m, [&](int k) { return m.find_value(k); },
        [&](bool on) { budget.deny = on; });
}

FL_TEST_CASE("refused try_set keeps existing HashMapLru entries #5945") {
    WriteBudget budget;
    // Large enough that nothing is evicted: only memory can refuse a write.
    fl::HashMapLru<int, Transfer> m(1000, &budget);
    check_refusal_keeps_entries(
        m, [&](int k) { return m.find_value(k); },
        [&](bool on) { budget.deny = on; });
}

FL_TEST_CASE("unordered_map rehash keeps move-only values, also when refused #5945") {
    WriteBudget budget;
    fl::unordered_map<int, Transfer> m(&budget);
    for (int i = 0; i < 4; ++i) FL_REQUIRE(m.try_set(i, Transfer(10 + i)));
    budget.deny = true;
    int calls = budget.calls;
    m.rehash(64);
    FL_CHECK_GT(budget.calls, calls);  // the rehash was attempted and refused
    for (int i = 0; i < 4; ++i) {
        FL_REQUIRE(m.find_value(i));
        FL_CHECK_EQ(m.find_value(i)->value, 10 + i);
    }
    budget.deny = false;
    calls = budget.calls;
    m.rehash(64);
    FL_CHECK_GT(budget.calls, calls);
    FL_CHECK_EQ(m.size(), 4u);
    for (int i = 0; i < 4; ++i) {
        FL_REQUIRE(m.find_value(i));
        FL_CHECK_EQ(m.find_value(i)->value, 10 + i);
    }
}

FL_TEST_CASE("relocation keeps move-only values #5945") {
    // flat_map and unordered_map_small relocate on reserve(). HashMapLru
    // rehashes its table as it fills. fl::map nodes never move.
    fl::flat_map<int, Transfer> flat;
    fl::unordered_map_small<int, Transfer> small;
    fl::HashMapLru<int, Transfer> lru(1000);
    fl::map<int, Transfer> tree;
    for (int i = 0; i < 4; ++i) {
        FL_REQUIRE(flat.try_set(i, Transfer(10 + i)));
        FL_REQUIRE(small.try_set(i, Transfer(10 + i)));
        FL_REQUIRE(lru.try_set(i, Transfer(10 + i)));
        FL_REQUIRE(tree.try_set(i, Transfer(10 + i)));
    }
    const Transfer *node = &tree.find(0)->second;
    flat.reserve(128);
    small.reserve(128);
    for (int i = 4; i < 64; ++i) {
        FL_REQUIRE(lru.try_set(i, Transfer(10 + i)));
        FL_REQUIRE(tree.try_set(i, Transfer(10 + i)));
    }
    FL_CHECK_EQ(node, &tree.find(0)->second);
    for (int i = 0; i < 4; ++i) {
        FL_CHECK_EQ(flat.find(i)->second.value, 10 + i);
        FL_CHECK_EQ(small.find(i)->second.value, 10 + i);
    }
    for (int i = 0; i < 64; ++i) {
        FL_REQUIRE(lru.find_value(i));
        FL_CHECK_EQ(lru.find_value(i)->value, 10 + i);
        FL_CHECK_EQ(tree.find(i)->second.value, 10 + i);
    }
}

FL_TEST_CASE("self-move keeps the entries of each map #5945") {
    fl::map<int, Transfer> tree;
    fl::flat_map<int, Transfer> flat;
    fl::unordered_map<int, Transfer> hash;
    fl::unordered_map_small<int, Transfer> small;
    fl::HashMapLru<int, Transfer> lru(4);
    FL_REQUIRE(tree.try_set(1, Transfer(11)));
    FL_REQUIRE(flat.try_set(1, Transfer(12)));
    FL_REQUIRE(hash.try_set(1, Transfer(13)));
    FL_REQUIRE(small.try_set(1, Transfer(14)));
    FL_REQUIRE(lru.try_set(1, Transfer(15)));

    // The container moved into itself.
    self_move(tree);
    self_move(flat);
    self_move(hash);
    self_move(small);
    self_move(lru);
    // A stored value moved into its own slot.
    FL_REQUIRE(lru.try_set(1, fl::move(*lru.find_value(1))));

    FL_CHECK_EQ(tree.size(), 1u);
    FL_CHECK_EQ(flat.size(), 1u);
    FL_CHECK_EQ(hash.size(), 1u);
    FL_CHECK_EQ(small.size(), 1u);
    FL_CHECK_EQ(lru.size(), 1u);
    FL_REQUIRE(tree.find(1) != tree.end());
    FL_REQUIRE(flat.find(1) != flat.end());
    FL_REQUIRE(hash.find_value(1));
    FL_REQUIRE(small.find(1) != small.end());
    FL_REQUIRE(lru.find_value(1));
    FL_CHECK_EQ(tree.find(1)->second.value, 11);
    FL_CHECK_EQ(flat.find(1)->second.value, 12);
    FL_CHECK_EQ(hash.find_value(1)->value, 13);
    FL_CHECK_EQ(small.find(1)->second.value, 14);
    FL_CHECK_EQ(lru.find_value(1)->value, 15);
}
