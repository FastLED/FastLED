#pragma once

#include "fl/stl/detail/map_write.h"

/*
unordered_map that is optimized for embedded devices. The unordered_map
will store upto N elements inline, and will spill over to a heap.
This unordered_map will try not to grow by detecting during rehash that
the number of tombstones is greater than the number of elements.
This will keep the memory from growing during multiple inserts
and removals.
*/

#include "fl/stl/align.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/private.h"  // IWYU pragma: keep
#include "fl/stl/hash.h"
#include "fl/stl/int.h"
#include "fl/math/math.h"
#include "fl/stl/assert.h"  // IWYU pragma: keep
#include "fl/stl/bit_cast.h"
#include "fl/stl/bitset.h"
#include "fl/stl/move.h"
#include "fl/stl/pair.h"
#include "fl/stl/type_traits.h"
#include "fl/stl/new.h"  // placement new for the rehash scratch  // IWYU pragma: keep
#include "fl/stl/vector.h"
#include "fl/stl/variant.h"
#include "fl/stl/unordered_map_basic.h"  // type-erased probing helper (#3235 Tier 1C)
#include "fl/stl/initializer_list.h"  // IWYU pragma: keep
#include "fl/stl/memory_resource.h"
#include "fl/stl/noexcept.h"

FL_DISABLE_WARNING_PUSH
FL_DISABLE_WARNING_SHORTEN_64_TO_32

namespace fl {

// // begin using declarations for stl compatibility
// use fl::equal_to;
// use fl::unordered_map;
// // end using declarations for stl compatibility

FL_DISABLE_WARNING_PUSH
FL_DISABLE_WARNING_NULL_DEREFERENCE
template <typename T> struct EqualTo {
    bool operator()(const T &a, const T &b) const FL_NO_EXCEPT { return a == b; }
};
FL_DISABLE_WARNING_POP

// -- unordered_map class
// ------------------------------------------------------------- Begin unordered_map
// class

#ifndef FASTLED_HASHMAP_INLINED_COUNT
#define FASTLED_HASHMAP_INLINED_COUNT 8
#endif

template <typename Key, typename T, typename Hash = Hash<Key>,
          typename KeyEqual = EqualTo<Key>,
          int INLINED_COUNT = FASTLED_HASHMAP_INLINED_COUNT>
class FL_ALIGN unordered_map {
  public:
    unordered_map() FL_NO_EXCEPT : unordered_map(FASTLED_HASHMAP_INLINED_COUNT, 0.7f) {}
    unordered_map(fl::size initial_capacity) FL_NO_EXCEPT : unordered_map(initial_capacity, 0.7f) {}

    explicit unordered_map(memory_resource* resource)
        FL_NO_EXCEPT : _buckets(resource), _size(0),
          _tombstones(0) {
        _buckets.resize(next_power_of_two(FASTLED_HASHMAP_INLINED_COUNT));
        fit_bitsets(next_power_of_two(FASTLED_HASHMAP_INLINED_COUNT));
        setLoadFactor(0.7f);
    }

    unordered_map(fl::size initial_capacity, float max_load)
        FL_NO_EXCEPT : _buckets(), _size(0), _tombstones(0) {
        _buckets.resize(next_power_of_two(initial_capacity));
        fit_bitsets(next_power_of_two(initial_capacity));
        setLoadFactor(max_load);
    }

    // Copy constructor
    unordered_map(const unordered_map& other) FL_NO_EXCEPT
        : _buckets(other._buckets.size()), _size(0), _tombstones(0),
          mLoadFactor(other.mLoadFactor), _hash(other._hash), _equal(other._equal) {
        fit_bitsets(other._buckets.size());
        if (_buckets.empty()) {
            return; // out of memory: an empty map, not a partial copy
        }
        // Copy all occupied entries using insert to properly hash them
        for (fl::size i = 0; i < other._buckets.size(); ++i) {
            if (other.is_occupied(i)) {
                insert(other._buckets[i].key, other._buckets[i].value);
            }
        }
    }

    // Move constructor
    unordered_map(unordered_map&& other) FL_NO_EXCEPT
        : _buckets(fl::move(other._buckets)), _size(other._size),
          _tombstones(other._tombstones), mLoadFactor(other.mLoadFactor),
          _occupied(fl::move(other._occupied)), _deleted(fl::move(other._deleted)),
          _hash(fl::move(other._hash)), _equal(fl::move(other._equal)) {
        // Reset other to valid empty state
        other._size = 0;
        other._tombstones = 0;
    }

    // Range constructor
    template<typename InputIt>
    unordered_map(InputIt first, InputIt last)
        FL_NO_EXCEPT : unordered_map(FASTLED_HASHMAP_INLINED_COUNT, 0.7f) {
        insert(first, last);
    }

    // Initializer list constructor
    unordered_map(fl::initializer_list<pair<Key, T>> init)
        FL_NO_EXCEPT : unordered_map(FASTLED_HASHMAP_INLINED_COUNT, 0.7f) {
        insert(init);
    }

    // Constructor with hash/equal/allocator parameters
    unordered_map(fl::size n, const Hash& hf, const KeyEqual& eq)
        FL_NO_EXCEPT : _buckets(next_power_of_two(n)), _size(0), _tombstones(0),
          _hash(hf), _equal(eq) {
        fit_bitsets(next_power_of_two(n));
        setLoadFactor(0.7f);
    }

    // Copy assignment operator. Out of memory: the map ends up empty.
    unordered_map& operator=(const unordered_map& other) FL_NO_EXCEPT {
        if (this != &other) {
            // Clear current content
            clear();

            // Resize if necessary
            if (_buckets.size() != other._buckets.size()) {
                _buckets.clear();
                _buckets.assign(other._buckets.size(), Entry{});
                fit_bitsets(other._buckets.size());
            }

            // Copy all occupied entries
            for (fl::size i = 0; i < _buckets.size(); ++i) {
                if (other.is_occupied(i)) {
                    _buckets[i] = other._buckets[i];
                    mark_occupied(i);
                    ++_size;
                }
            }

            mLoadFactor = other.mLoadFactor;
            _hash = other._hash;
            _equal = other._equal;
        }
        return *this;
    }

    // Move assignment operator
    unordered_map& operator=(unordered_map&& other) FL_NO_EXCEPT {
        if (this != &other) {
            _buckets = fl::move(other._buckets);
            _size = other._size;
            _tombstones = other._tombstones;
            mLoadFactor = other.mLoadFactor;
            _occupied = fl::move(other._occupied);
            _deleted = fl::move(other._deleted);
            _hash = fl::move(other._hash);
            _equal = fl::move(other._equal);

            // Reset other to valid empty state
            other._size = 0;
            other._tombstones = 0;
        }
        return *this;
    }

    // Initializer list assignment operator
    unordered_map& operator=(fl::initializer_list<pair<Key, T>> init) FL_NO_EXCEPT {
        clear();
        insert(init);
        return *this;
    }

    void setLoadFactor(float f) FL_NO_EXCEPT {
        f = fl::clamp(f, 0.f, 1.f);
        mLoadFactor = fl::map_range<float, u8>(f, 0.f, 1.f, 0, 255);
    }

    // Iterator support.
    struct iterator {
        // Standard iterator typedefs
        // using difference_type = std::ptrdiff_t;
        using value_type = pair<const Key, T>;  // Keep const Key as per standard
        using pointer = value_type *;
        using reference = value_type &;
        using iterator_category = fl::forward_iterator_tag;

        iterator() FL_NO_EXCEPT : _map(nullptr), _idx(0) {}
        iterator(unordered_map *m, fl::size idx) FL_NO_EXCEPT : _map(m), _idx(idx) {
            advance_to_occupied();
        }

        reference operator*() const FL_NO_EXCEPT {
            auto &e = _map->_buckets[_idx];
            // Entry and pair<const Key, T> have the same memory layout
            // Safe to reinterpret since we only add const to Key
            return *fl::bit_cast<value_type*>(&e);
        }

        pointer operator->() const FL_NO_EXCEPT {
            return &(operator*());
        }

        iterator &operator++() FL_NO_EXCEPT {
            ++_idx;
            advance_to_occupied();
            return *this;
        }

        iterator operator++(int) FL_NO_EXCEPT {
            iterator tmp = *this;
            ++(*this);
            return tmp;
        }

        bool operator==(const iterator &o) const FL_NO_EXCEPT {
            return _map == o._map && _idx == o._idx;
        }
        bool operator!=(const iterator &o) const FL_NO_EXCEPT { return !(*this == o); }

        void advance_to_occupied() FL_NO_EXCEPT {
            if (!_map)
                return;
            fl::size cap = _map->_buckets.size();
            while (_idx < cap && !_map->is_occupied(_idx))
                ++_idx;
        }

      private:
        unordered_map *_map;
        fl::size _idx;
        friend class unordered_map;
    };

    struct const_iterator {
        // Standard iterator typedefs
        // using difference_type = std::ptrdiff_t;
        using value_type = pair<const Key, T>;
        using pointer = const value_type *;
        using reference = const value_type &;
        using iterator_category = fl::forward_iterator_tag;

        const_iterator() FL_NO_EXCEPT : _map(nullptr), _idx(0) {}
        const_iterator(const unordered_map *m, fl::size idx) FL_NO_EXCEPT : _map(m), _idx(idx) {
            advance_to_occupied();
        }
        const_iterator(const iterator &it) FL_NO_EXCEPT : _map(it._map), _idx(it._idx) {}

        reference operator*() const FL_NO_EXCEPT {
            auto &e = _map->_buckets[_idx];
            // Entry and pair<const Key, T> have the same memory layout
            // Safe to reinterpret since we only add const to Key
            return *fl::bit_cast<const value_type*>(&e);
        }

        pointer operator->() const FL_NO_EXCEPT {
            return &(operator*());
        }

        const_iterator &operator++() FL_NO_EXCEPT {
            ++_idx;
            advance_to_occupied();
            return *this;
        }

        const_iterator operator++(int) FL_NO_EXCEPT {
            const_iterator tmp = *this;
            ++(*this);
            return tmp;
        }

        bool operator==(const const_iterator &o) const FL_NO_EXCEPT {
            return _map == o._map && _idx == o._idx;
        }
        bool operator!=(const const_iterator &o) const FL_NO_EXCEPT { return !(*this == o); }

        void advance_to_occupied() FL_NO_EXCEPT {
            if (!_map)
                return;
            fl::size cap = _map->_buckets.size();
            while (_idx < cap && !_map->is_occupied(_idx))
                ++_idx;
        }

        friend class unordered_map;

      private:
        const unordered_map *_map;
        fl::size _idx;
    };

    iterator begin() FL_NO_EXCEPT { return iterator(this, 0); }
    iterator end() FL_NO_EXCEPT { return iterator(this, _buckets.size()); }
    const_iterator begin() const FL_NO_EXCEPT { return const_iterator(this, 0); }
    const_iterator end() const FL_NO_EXCEPT { return const_iterator(this, _buckets.size()); }
    const_iterator cbegin() const FL_NO_EXCEPT { return const_iterator(this, 0); }
    const_iterator cend() const FL_NO_EXCEPT {
        return const_iterator(this, _buckets.size());
    }

    static bool NeedsRehash(fl::size size, fl::size bucket_size, fl::size tombstones,
                            u8 load_factor) FL_NO_EXCEPT {
        // (size + tombstones) << 8   : multiply numerator by 256
        // capacity * max_load : denominator * threshold
        u32 lhs = (size + tombstones) << 8;
        u32 rhs = (bucket_size * load_factor);
        return lhs > rhs;
    }

    // returns true if (size + tombs)/capacity > _max_load/256
    bool needs_rehash() const FL_NO_EXCEPT {
        // A moved-from map has no buckets.
        return _buckets.empty() ||
               NeedsRehash(_size, _buckets.size(), _tombstones, mLoadFactor);
    }

    // insert or overwrite - returns pair<iterator, bool>
    // iterator points to element, bool is true if inserted, false if updated
    pair<iterator, bool> insert(const Key &key, const T &value) FL_NO_EXCEPT {
        return add_or_assign(key, value);
    }

    // Move version of insert - returns pair<iterator, bool>
    // iterator points to element, bool is true if inserted, false if updated
    pair<iterator, bool> insert(Key &&key, T &&value) FL_NO_EXCEPT {
        return add_or_assign(fl::move(key), fl::move(value));
    }

    // Pair-based insert (const) - std::unordered_map compatible
    // Insert a pair<const Key, T> or pair<Key, T>
    pair<iterator, bool> insert(const pair<Key, T> &kv) FL_NO_EXCEPT {
        return insert(kv.first, kv.second);
    }

    // Pair-based insert (move) - std::unordered_map compatible
    // Insert a pair<const Key, T> or pair<Key, T> with move semantics
    pair<iterator, bool> insert(pair<Key, T> &&kv) FL_NO_EXCEPT {
        return insert(fl::move(kv.first), fl::move(kv.second));
    }

    // Range insert - insert elements from iterator range [first, last)
    // std::unordered_map compatible
    template<typename InputIt>
    void insert(InputIt first, InputIt last) FL_NO_EXCEPT {
        for (; first != last; ++first) {
            insert(*first);  // Uses pair-based insert
        }
    }

    // Initializer list insert - std::unordered_map compatible
    // Insert elements from an initializer list like: m.insert({{1, "a"}, {2, "b"}})
    void insert(fl::initializer_list<pair<Key, T>> init) FL_NO_EXCEPT {
        for (const auto& kv : init) {
            insert(kv);  // Uses pair-based insert
        }
    }

    // Checked insertion or replacement. Keep operator[] for sketch compatibility.
    template <typename M = T>
    fl::enable_if_t<fl::is_same<M, T>::value, bool>
    try_set(const Key &key, typename detail::write_argument<M>::type input) FL_NO_EXCEPT {
        T &value = detail::write_argument<M>::get(input);
        // find_or_add stores a new value only after acquiring its bucket.
        auto slot = find_or_add(needs_rehash(), key, fl::move(value));
        if (slot.first == npos()) return false;
        if (!slot.second) {
            detail::assign_mapped(_buckets[slot.first].value, fl::move(value));
        }
        return true;
    }

    // insert_or_assign() - C++17: insert new element or update existing
    // Returns pair<iterator, bool> where bool is true if inserted, false if updated
    pair<iterator, bool> insert_or_assign(const Key &key, T &&value) FL_NO_EXCEPT {
        return add_or_assign(key, fl::move(value));
    }

    // insert_or_assign() with move key - C++17
    pair<iterator, bool> insert_or_assign(Key &&key, T &&value) FL_NO_EXCEPT {
        return add_or_assign(fl::move(key), fl::move(value));
    }

    // emplace() - construct element in-place from arguments
    // For pairs, accepts (key, value) arguments to construct pair<Key, T>
    template<typename... Args>
    pair<iterator, bool> emplace(Args&&... args) FL_NO_EXCEPT {
        // Construct a pair from the arguments
        pair<Key, T> kv(fl::forward<Args>(args)...);
        // Use move-based insert since we just constructed this pair
        return insert(fl::move(kv));
    }

    // emplace_hint() - construct element in-place with hint
    // Hint is ignored for hash maps (no spatial locality benefits)
    template<typename... Args>
    iterator emplace_hint(const_iterator hint, Args&&... args) FL_NO_EXCEPT {
        (void)hint;  // Hint is ignored in hash maps
        return emplace(fl::forward<Args>(args)...).first;
    }

    // try_emplace() - C++17: emplace only if key doesn't exist
    // Advantage: doesn't move key if element already exists
    template<typename... Args>
    pair<iterator, bool> try_emplace(const Key& k, Args&&... args) FL_NO_EXCEPT {
        const pair<fl::size, bool> p = find_or_add(needs_rehash(), k, EmplaceTag{}, fl::forward<Args>(args)...);
        return {iterator_at(p.first), p.second};
    }

    // try_emplace() with move key - C++17
    template<typename... Args>
    pair<iterator, bool> try_emplace(Key&& k, Args&&... args) FL_NO_EXCEPT {
        const pair<fl::size, bool> p = find_or_add(needs_rehash(), fl::move(k), EmplaceTag{}, fl::forward<Args>(args)...);
        return {iterator_at(p.first), p.second};
    }

    // remove key; returns true if removed
    bool remove(const Key &key) FL_NO_EXCEPT {
        auto idx = find_index(key);
        if (idx == npos())
            return false;
        mark_deleted(idx);
        --_size;
        ++_tombstones;
        return true;
    }

    bool erase(const Key &key) FL_NO_EXCEPT { return remove(key); }

    // Iterator-based erase - more efficient when you already have the iterator position
    iterator erase(iterator it) FL_NO_EXCEPT {
        if (it == end() || it._map != this) {
            return end(); // Invalid iterator
        }

        // Mark the current position as deleted
        mark_deleted(it._idx);
        --_size;
        ++_tombstones;

        // Advance to next valid element and return iterator to it
        ++it._idx;
        it.advance_to_occupied();
        return it;
    }

    // Range erase - erase elements in range [first, last)
    iterator erase(const_iterator first, const_iterator last) FL_NO_EXCEPT {
        if (first._map != this || last._map != this) {
            return end(); // Invalid iterators
        }

        // Erase each element in the range
        // We need to convert const_iterator to iterator for the return value
        iterator current(this, first._idx);
        current.advance_to_occupied();

        while (current != end() && current._idx < last._idx) {
            fl::size idx_to_erase = current._idx;
            ++current;
            current.advance_to_occupied();

            // Erase the element at idx_to_erase
            mark_deleted(idx_to_erase);
            --_size;
            ++_tombstones;
        }

        return current;
    }

    void clear() FL_NO_EXCEPT {
        _buckets.assign(_buckets.size(), Entry{});
        _occupied.reset();
        _deleted.reset();
        _size = _tombstones = 0;
    }

    // swap() - swap contents with another unordered_map
    void swap(unordered_map& other) FL_NO_EXCEPT {
        // Swap all member variables
        _buckets.swap(other._buckets);
        fl::swap(_size, other._size);
        fl::swap(_tombstones, other._tombstones);
        fl::swap(mLoadFactor, other.mLoadFactor);
        fl::swap(_occupied, other._occupied);
        fl::swap(_deleted, other._deleted);
        fl::swap(_hash, other._hash);
        fl::swap(_equal, other._equal);
    }

    // find pointer to value or nullptr
    T *find_value(const Key &key) FL_NO_EXCEPT {
        auto idx = find_index(key);
        return idx == npos() ? nullptr : &_buckets[idx].value;
    }

    const T *find_value(const Key &key) const FL_NO_EXCEPT {
        auto idx = find_index(key);
        return idx == npos() ? nullptr : &_buckets[idx].value;
    }

    iterator find(const Key &key) FL_NO_EXCEPT {
        auto idx = find_index(key);
        return idx == npos() ? end() : iterator(this, idx);
    }

    const_iterator find(const Key &key) const FL_NO_EXCEPT {
        auto idx = find_index(key);
        return idx == npos() ? end() : const_iterator(this, idx);
    }

    bool contains(const Key &key) const FL_NO_EXCEPT {
        auto idx = find_index(key);
        return idx != npos();
    }

    // at() - bounds-checked access, asserts if key not found
    T &at(const Key &key) FL_NO_EXCEPT {
        T* value = find_value(key);
        FASTLED_ASSERT(value != nullptr, "unordered_map::at: key not found");
        return *value;
    }

    const T &at(const Key &key) const FL_NO_EXCEPT {
        const T* value = find_value(key);
        FASTLED_ASSERT(value != nullptr, "unordered_map::at: key not found");
        return *value;
    }

    // count() - returns 0 or 1 (unordered_map has unique keys)
    fl::size count(const Key &key) const FL_NO_EXCEPT {
        return contains(key) ? 1 : 0;
    }

    // equal_range() - returns pair of iterators [it, it+1) or [end, end)
    pair<iterator, iterator> equal_range(const Key &key) FL_NO_EXCEPT {
        iterator it = find(key);
        if (it == end()) {
            return {end(), end()};
        }
        iterator next = it;
        ++next;
        return {it, next};
    }

    pair<const_iterator, const_iterator> equal_range(const Key &key) const FL_NO_EXCEPT {
        const_iterator it = find(key);
        if (it == end()) {
            return {end(), end()};
        }
        const_iterator next = it;
        ++next;
        return {it, next};
    }

    // access or default-construct
    // If the map is full and out of memory, this asserts and returns a per-map
    // dummy value. Use insert_or_assign() or try_emplace() to detect that.
    T &operator[](const Key &key) FL_NO_EXCEPT {
        const fl::size idx = find_or_add(false, key, EmplaceTag{}).first;
        if (idx == npos()) {
            FASTLED_ASSERT(false, "unordered_map::operator[]: Failed to allocate after rehash");
            return mFailedAccess.template emplace<T>();
        }
        return _buckets[idx].value;
    }

    fl::size size() const FL_NO_EXCEPT { return _size; }
    bool empty() const FL_NO_EXCEPT { return _size == 0; }
    fl::size capacity() const FL_NO_EXCEPT { return _buckets.size(); }

    // max_size() - theoretical maximum size
    fl::size max_size() const FL_NO_EXCEPT {
        // Return the maximum value that fl::size can hold, divided by the size of Entry
        // to be conservative about memory limits
        return static_cast<fl::size>(-1) / sizeof(Entry);
    }

    // hash_function() - return the hash functor
    Hash hash_function() const FL_NO_EXCEPT { return _hash; }

    // key_eq() - return the key equality predicate
    KeyEqual key_eq() const FL_NO_EXCEPT { return _equal; }

    // Hash Policy Interface

    // load_factor() - current load factor (size / bucket_count)
    float load_factor() const FL_NO_EXCEPT {
        if (_buckets.size() == 0) {
            return 0.0f;
        }
        return static_cast<float>(_size) / static_cast<float>(_buckets.size());
    }

    // max_load_factor() - get maximum load factor
    float max_load_factor() const FL_NO_EXCEPT {
        // mLoadFactor is stored as u8 (0-255) representing 0.0-1.0
        return static_cast<float>(mLoadFactor) / 255.0f;
    }

    // max_load_factor(float ml) - set maximum load factor
    void max_load_factor(float ml) FL_NO_EXCEPT {
        setLoadFactor(ml);
    }

    // bucket_count() - number of buckets
    fl::size bucket_count() const FL_NO_EXCEPT {
        return _buckets.size();
    }

    // rehash(size_type n) - change number of buckets to at least n
    void rehash(fl::size n) FL_NO_EXCEPT {
        // Ensure n is at least as large as the current number of elements
        fl::size min_buckets = _size;
        if (n < min_buckets) {
            n = min_buckets;
        }

        // Only rehash if we need more buckets than we currently have
        if (n > _buckets.size()) {
            rehash_internal(n);
        }
        // If n <= current bucket count, do nothing (std::unordered_map behavior)
    }

    // reserve(size_type n) - reserve capacity for at least n elements
    void reserve(fl::size n) FL_NO_EXCEPT {
        // Calculate required buckets to hold n elements without exceeding load factor
        float max_lf = max_load_factor();
        if (max_lf <= 0.0f) {
            max_lf = 0.7f; // Default if somehow zero
        }
        // Required buckets = ceil(n / max_load_factor)
        fl::size required_buckets = static_cast<fl::size>(
            static_cast<float>(n) / max_lf + 0.999999f // Add almost 1 to simulate ceil
        );
        if (required_buckets > _buckets.size()) {
            rehash(required_buckets);
        }
    }

  private:
    static fl::size npos() FL_NO_EXCEPT {
        return static_cast<fl::size>(-1);
    }

    // Helper methods to check entry state
    bool is_occupied(fl::size idx) const FL_NO_EXCEPT { return _occupied.test(idx); }

    bool is_deleted(fl::size idx) const FL_NO_EXCEPT { return _deleted.test(idx); }

    bool is_empty(fl::size idx) const FL_NO_EXCEPT {
        return !is_occupied(idx) && !is_deleted(idx);
    }

    void mark_occupied(fl::size idx) FL_NO_EXCEPT {
        if (is_deleted(idx)) {
            --_tombstones;
        }
        _occupied.set(idx);
        _deleted.reset(idx);
    }

    void mark_deleted(fl::size idx) FL_NO_EXCEPT {
        _occupied.reset(idx);
        _deleted.set(idx);
    }

    using EntryAlign = max_align<Key, T>;
    struct FL_ALIGN_AS_T(EntryAlign::value) Entry {
        Key key;
        T value;
        void swap(Entry &other) FL_NO_EXCEPT {
            fl::swap(key, other.key);
            fl::swap(value, other.value);
        }
    };

    static fl::size next_power_of_two(fl::size n) FL_NO_EXCEPT {
        fl::size p = 1;
        while (p < n)
            p <<= 1;
        return p;
    }

    pair<fl::size, bool> find_slot(const Key &key) const FL_NO_EXCEPT {
        const fl::size cap = _buckets.size();
        const fl::size mask = cap - 1;
        const fl::size h = _hash(key) & mask;
        fl::size first_tomb = npos();

        // Probe sequence comes from the shared (non-template) helper -- avoids
        // duplicating the (cap <= 8 ? linear : triangular)
        // branch logic across every unordered_map<K, V, Hash, Equal>
        // instantiation. See FastLED #3235 Tier 1C.
        for (fl::size i = 0; i < cap; ++i) {
            const fl::size idx = detail::unordered_map_probe_idx(h, i, mask, cap);

            if (is_empty(idx))
                return {first_tomb != npos() ? first_tomb : idx, true};
            if (is_deleted(idx)) {
                if (first_tomb == npos())
                    first_tomb = idx;
            } else if (is_occupied(idx) && _equal(_buckets[idx].key, key)) {
                return {idx, false};
            }
        }

        // No empty bucket. A deleted one can still take the key.
        return {first_tomb, first_tomb != npos()};
    }

    fl::size find_index(const Key &key) const FL_NO_EXCEPT {
        const fl::size cap = _buckets.size();
        const fl::size mask = cap - 1;
        const fl::size h = _hash(key) & mask;

        // Probe via the shared helper -- see find_slot() comment above.
        for (fl::size i = 0; i < cap; ++i) {
            const fl::size idx = detail::unordered_map_probe_idx(h, i, mask, cap);
            if (is_empty(idx))
                return npos();
            if (is_occupied(idx) && _equal(_buckets[idx].key, key))
                return idx;
        }

        return npos();
    }

    // Sizes the bitsets for a new table of `cap` buckets. If memory ran out for
    // them or for the buckets, use no buckets, as a moved-from map does; the
    // next insert tries again.
    void fit_bitsets(fl::size cap) FL_NO_EXCEPT {
        if (_buckets.size() < cap ||
            !detail::unordered_map_resize_bitsets(_occupied, _deleted, cap)) {
            _buckets.clear();
        }
    }

    using Buckets = fl::vector_inlined<Entry, INLINED_COUNT>;

    fl::memory_resource* scratch_resource() const FL_NO_EXCEPT {
        fl::memory_resource* resource = _buckets.get_resource();
        return resource ? resource : fl::default_memory_resource();
    }

    // Allocates a table of `cap` default entries and makes room for it in the
    // bitsets. Out of memory: returns null, and the map stays as it is.
    // The table object holds an inline Entry buffer that is too big for an
    // embedded task stack: growing an RPC registry overflowed ESP8266's 4 KB
    // loop stack (#4926) and used 3.7 KB of the ESP32-C6 loop task's 8 KB
    // (#2993).
    Buckets* new_table(fl::size cap) FL_NO_EXCEPT {
        if (!detail::unordered_map_resize_bitsets(_occupied, _deleted, cap)) {
            return nullptr;
        }
        fl::memory_resource* resource = scratch_resource();
        void* mem = resource->allocate(sizeof(Buckets));
        if (mem == nullptr) {
            return nullptr;
        }
        Buckets* table = new (mem) Buckets(resource);
        table->resize(cap);  // Default construct each bucket, including move-only values.
        if (table->size() < cap) {
            delete_table(table);
            return nullptr;
        }
        return table;
    }

    void delete_table(Buckets* table) const FL_NO_EXCEPT {
        table->~Buckets();
        scratch_resource()->deallocate(table, sizeof(Buckets));
    }

    // Moves every entry into `table` and uses it from now on. `added` is the
    // bucket of an entry that the caller has already stored there, or npos().
    void adopt_table(Buckets* table, fl::size added) FL_NO_EXCEPT {
        const fl::size cap = table->size();
        const fl::size mask = cap - 1;
        // The new table has no deleted buckets, so _deleted can record its
        // used ones until the two bitsets change places.
        _deleted.reset();
        if (added != npos()) {
            _deleted.set(added);
            ++_size;
        }
        for (fl::size i = 0; i < _buckets.size(); ++i) {
            if (!is_occupied(i)) {
                continue;
            }
            Entry& entry = _buckets[i];
            const fl::size h = _hash(entry.key) & mask;
            fl::size idx = h;
            for (fl::size n = 1; _deleted.test(idx); ++n) {
                idx = detail::unordered_map_probe_idx(h, n, mask, cap);
            }
            (*table)[idx].key = fl::move(entry.key);
            (*table)[idx].value = fl::move(entry.value);
            _deleted.set(idx);
        }
        _buckets.clear();
        _buckets.swap(*table);
        delete_table(table);

        fl::swap(_occupied, _deleted);
        _deleted.reset();
        _tombstones = 0;
    }

    // Out of memory: the map stays as it is.
    void rehash_internal(fl::size new_cap) FL_NO_EXCEPT {
        Buckets* table = new_table(next_power_of_two(new_cap));
        if (table != nullptr) {
            adopt_table(table, npos());
        }
    }

    // insert() assigns, so T needs no copy constructor. Emplacing constructs
    // and then moves, so T needs no copy assignment.
    struct EmplaceTag {};
    static void store(T& dst, const T& value) FL_NO_EXCEPT { dst = value; }
    static void store(T& dst, T&& value) FL_NO_EXCEPT { dst = fl::move(value); }
    template <typename... Args>
    static void store(T& dst, EmplaceTag, Args&&... args) FL_NO_EXCEPT {
        dst = T(fl::forward<Args>(args)...);
    }

    // Returns the bucket of `key`, and whether the key is new. A new key gets
    // its value from store(value, args...). Returns npos() if the map is full and cannot
    // grow; the arguments are then untouched.
    template <typename K, typename... Args>
    pair<fl::size, bool> find_or_add(bool over_limit, K&& key, Args&&... args) FL_NO_EXCEPT {
        const pair<fl::size, bool> p = find_slot(key);
        const fl::size idx = p.first;
        if (idx != npos() && !p.second) {
            return p;
        }
        if (over_limit || idx == npos()) {
            // More deleted buckets than entries: clean up, do not grow.
            const fl::size cap = _buckets.size();
            Buckets* table = new_table(next_power_of_two(_tombstones > _size ? cap : cap * 2));
            if (table != nullptr) {
                // Store the new entry before the others move: the arguments
                // may refer to one of them.
                const fl::size added = _hash(key) & (table->size() - 1);
                Entry& entry = (*table)[added];
                entry.key = fl::forward<K>(key);
                store(entry.value, fl::forward<Args>(args)...);
                adopt_table(table, added);
                return {added, true};
            }
            if (idx == npos()) {
                return p;
            }
        }
        Entry& entry = _buckets[idx];
        entry.key = fl::forward<K>(key);
        store(entry.value, fl::forward<Args>(args)...);
        mark_occupied(idx);
        ++_size;
        return p;
    }

    iterator iterator_at(fl::size idx) FL_NO_EXCEPT {
        return idx == npos() ? end() : iterator(this, idx);
    }

    template <typename K, typename V>
    pair<iterator, bool> add_or_assign(K&& key, V&& value) FL_NO_EXCEPT {
        const pair<fl::size, bool> p =
            find_or_add(needs_rehash(), fl::forward<K>(key), fl::forward<V>(value));
        if (p.first != npos() && !p.second) {
            _buckets[p.first].value = fl::forward<V>(value);  // not used yet
        }
        return {iterator_at(p.first), p.second};
    }

  public:
    /// Equality comparison (map equality: same key-value pairs, order-independent)
    bool operator==(const unordered_map& other) const FL_NO_EXCEPT {
        if (size() != other.size()) return false;
        for (const auto& kv : *this) {
            auto it = other.find(kv.first);
            if (it == other.end() || it->second != kv.second) return false;
        }
        return true;
    }

    /// Inequality comparison
    bool operator!=(const unordered_map& other) const FL_NO_EXCEPT {
        return !(*this == other);
    }

    memory_resource* get_memory_resource() const FL_NO_EXCEPT { return _buckets.get_resource(); }

  private:
    fl::vector_inlined<Entry, INLINED_COUNT> _buckets;
    fl::size _size;
    fl::size _tombstones;
    u8 mLoadFactor;
    fl::bitset<1024> _occupied;
    fl::bitset<1024> _deleted;
    Hash _hash;
    KeyEqual _equal;
    // Per-map storage for a failed subscript. Never allocate during recovery.
    fl::variant<T> mFailedAccess;
};

// begin using declarations for stl compatibility
template <typename T> using equal_to = EqualTo<T>;

// Legacy alias for backwards compatibility - use fl::unordered_map instead
template <typename Key, typename T, typename Hash = Hash<Key>,
          typename KeyEqual = equal_to<Key>>
using hash_map = unordered_map<Key, T, Hash, KeyEqual>;
// end using declarations for stl compatibility

} // namespace fl

FL_DISABLE_WARNING_POP
