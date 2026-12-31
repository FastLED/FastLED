#pragma once

#include "fl/stl/detail/map_write.h"

/*
LRU (Least Recently Used) unordered_map that is optimized for embedded devices.
This unordered_map has a maximum size and will automatically evict the least
recently used items when it reaches capacity.
*/

#include "fl/stl/unordered_map.h"
#include "fl/stl/type_traits.h"
#include "fl/stl/hash.h"
#include "fl/stl/int.h"
#include "fl/stl/memory_resource.h"
#include "fl/stl/noexcept.h"

namespace fl {

template <typename Key, typename T, typename Hash = Hash<Key>,
          typename KeyEqual = EqualTo<Key>,
          int INLINED_COUNT = FASTLED_HASHMAP_INLINED_COUNT>
class HashMapLru {
  private:
    // Wrapper for values that includes access time tracking
    struct ValueWithTimestamp {
        T value;
        u32 last_access_time;

        ValueWithTimestamp() FL_NO_EXCEPT : last_access_time(0) {}
        ValueWithTimestamp(const T &v, u32 time)
            : value(v), last_access_time(time) {}
        ValueWithTimestamp(T &&v, u32 time) FL_NO_EXCEPT
            : value(fl::move(v)), last_access_time(time) {}
    };

  public:
    HashMapLru(fl::size max_size) : mMaxSize(max_size), mCurrentTime(0) {
        // Ensure max size is at least 1
        if (mMaxSize < 1)
            mMaxSize = 1;
    }

    HashMapLru(fl::size max_size, memory_resource* resource)
        : mMap(resource), mMaxSize(max_size), mCurrentTime(0) {
        if (mMaxSize < 1)
            mMaxSize = 1;
    }

    void setMaxSize(fl::size max_size) {
        mMaxSize = max_size < 1 ? 1 : max_size;
        while (mMap.size() > mMaxSize) {
            T released = T();
            evictOldest(released);
        }
    }

    void swap(HashMapLru &other) {
        fl::swap(mMap, other.mMap);
        fl::swap(mMaxSize, other.mMaxSize);
        fl::swap(mCurrentTime, other.mCurrentTime);
    }

    // Checked insertion or replacement. Keep operator[] for sketch compatibility.
    template <typename M = T>
    fl::enable_if_t<fl::is_same<M, T>::value, bool>
    try_set(const Key &key, typename detail::write_argument<M>::type input) FL_NO_EXCEPT {
        T &value = detail::write_argument<M>::get(input);
        // Acquire the new bucket before eviction so refusal keeps the old LRU.
        // The input can alias a bucket. Consume it inside emplacement,
        // before rehash relocates that bucket.
        auto result = mMap.try_emplace(key, fl::move(value), mCurrentTime);
        if (result.first == mMap.end()) return false;
        if (!result.second) {
            auto &entry = result.first->second;
            detail::assign_mapped(entry.value, fl::move(value));
            entry.last_access_time = mCurrentTime;
        }
        ++mCurrentTime;
        if (mMap.size() > mMaxSize) {
            T released = T();
            evictOldest(released);
        }
        return true;
    }

    // Insert or update a key-value pair
    void insert(const Key &key, const T &value) {
        // Only evict if we're at capacity AND this is a new key
        const ValueWithTimestamp *existing = mMap.find_value(key);

        auto curr = mCurrentTime++;

        if (existing) {
            // Update the value and access time
            ValueWithTimestamp &vwt =
                const_cast<ValueWithTimestamp &>(*existing);
            vwt.value = value;
            vwt.last_access_time = curr;
            return;
        }
        // Copy both first: they may refer to the entry that is evicted.
        Key new_key;
        new_key = key;
        ValueWithTimestamp vwt(value, curr);
        // Its destructor may insert into this map, so it goes last.
        T released = T();
        if (mMap.size() >= mMaxSize) {
            evictOldest(released);
        }
        mMap.insert(new_key, vwt);
    }

    // Get value for key, returns nullptr if not found
    T *find_value(const Key &key) {
        ValueWithTimestamp *vwt = mMap.find_value(key);
        if (vwt) {
            // Update access time
            auto curr = mCurrentTime++;
            vwt->last_access_time = curr;
            return &vwt->value;
        }
        return nullptr;
    }

    // Get value for key, returns nullptr if not found (const version)
    const T *find_value(const Key &key) const {
        const ValueWithTimestamp *vwt = mMap.find_value(key);
        return vwt ? &vwt->value : nullptr;
    }

    // Access operator - creates entry if not exists
    T &operator[](const Key &key) FL_NO_EXCEPT {
        // If we're at capacity and this is a new key, evict oldest
        auto curr = mCurrentTime++;

        auto entry = mMap.find_value(key);
        if (entry) {
            // Update access time
            entry->last_access_time = curr;
            return entry->value;
        }

        Key new_key;
        new_key = key; // may refer to the entry that is evicted
        if (mMap.size() >= mMaxSize) {
            // Take the free slot before the evicted value is destroyed: its
            // destructor may insert into this map.
            T released = T();
            evictOldest(released);
            mMap[new_key].last_access_time = curr;
        }

        // Get or create entry and update timestamp
        // mCurrentTime++;
        ValueWithTimestamp &vwt = mMap[new_key];
        vwt.last_access_time = curr;
        return vwt.value;
    }

    // Remove a key
    bool remove(const Key &key) {
        T released = T();
        return take(key, released);
    }

    // Clear the map
    void clear() {
        mMap.clear();
        mCurrentTime = 0;
    }

    // Size accessors
    fl::size size() const { return mMap.size(); }
    bool empty() const { return mMap.empty(); }
    fl::size capacity() const { return mMaxSize; }
    memory_resource* get_memory_resource() const { return mMap.get_memory_resource(); }

  private:
    // Remove a key and move its value out. The map would keep a removed value
    // until its bucket is used again. The caller destroys `released` last:
    // `key` may refer to it, and its destructor may use this map.
    bool take(const Key &key, T &released) {
        ValueWithTimestamp *vwt = mMap.find_value(key);
        if (!vwt) {
            return false;
        }
        mMap.remove(key);
        fl::swap(released, vwt->value);
        return true;
    }

    // Evict the least recently used item
    void evictOldest(T &released) {
        if (mMap.empty())
            return;

        // Find the entry with the greatest age. The subtraction stays right
        // when mCurrentTime wraps around.
        Key oldest_key;
        u32 oldest_age = 0;
        bool found = false;

        for (auto it = mMap.begin(); it != mMap.end(); ++it) {
            const auto &entry = *it;
            const ValueWithTimestamp &vwt = entry.second;

            const u32 age = mCurrentTime - vwt.last_access_time;
            if (!found || age > oldest_age) {
                oldest_age = age;
                oldest_key = entry.first;
                found = true;
            }
        }

        // Remove the oldest entry
        if (found) {
            take(oldest_key, released);
        }
    }

    unordered_map<Key, ValueWithTimestamp, Hash, KeyEqual, INLINED_COUNT> mMap;
    fl::size mMaxSize;
    u32 mCurrentTime;
};

} // namespace fl
