#include "platforms/is_platform.h"
#include "fl/stl/allocator.h"
#include "fl/stl/int.h"
#include "fl/stl/singleton.h"
#include "fl/stl/cstddef.h"
#include "fl/stl/cstdlib.h"
#include "fl/stl/string.h"
#include "fl/stl/cstring.h"
#include "fl/stl/compiler_control.h"

#ifdef FL_IS_ESP32
#include "esp_heap_caps.h"
#include "esp_system.h"
// IWYU pragma: begin_keep
#include "platforms/esp/esp_version.h"  // ok platform headers
#include "fl/stl/noexcept.h"
// IWYU pragma: end_keep // ok platform headers
#endif

namespace fl {

// Explicit instantiations for commonly used allocator types
// This ensures the constexpr static members are defined for these types
template struct allocator_traits<allocator<int>>;
template struct allocator_traits<allocator_realloc<int>>;
template struct allocator_traits<allocator_psram<int>>;
template struct allocator_traits<allocator_slab<int>>;

// Define constexpr static members for allocator_traits (C++11 requires this for ODR-used variables)
template <typename Allocator>
constexpr bool allocator_traits<Allocator>::has_reallocate_v;

template <typename Allocator>
constexpr bool allocator_traits<Allocator>::has_allocate_at_least_v;

namespace {

#ifdef FL_IS_ESP32
// On esp32, attempt to always allocate in psram first.
void *DefaultAlloc(fl::size size) {
#ifdef FL_VECTOR_PSRAM_ALWAYS_SRAM
    // FL_VECTOR_PSRAM_ALWAYS_SRAM: skip PSRAM, use default (SRAM) only.
    void *out = heap_caps_malloc(size, MALLOC_CAP_DEFAULT);
#else
    void *out = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (out == nullptr) {
        // Fallback to default allocator.
        out = heap_caps_malloc(size, MALLOC_CAP_DEFAULT);
    }
#endif
    return out;
}
void DefaultFree(void *ptr) { heap_caps_free(ptr); }
#else
void *DefaultAlloc(fl::size size) FL_NO_EXCEPT { return malloc(size); }
void DefaultFree(void *ptr) FL_NO_EXCEPT { free(ptr); }
#endif

void *(*Alloc)(fl::size) = DefaultAlloc;
void (*Dealloc)(void *) = DefaultFree;

#if defined(FASTLED_TESTING)
// Test hook interface pointer. Storage lives inside a Singleton so
// `--gc-sections` can drop it together with Singleton<T>::instance() when no
// test installs a hook (FastLED#3484 / #3481).
// Already inside this file's anonymous namespace.
//
// Safe to call from inside Malloc()/Free(): Singleton<T>::instance()
// placement-news into a static char buffer and never touches the heap, so
// routing the hook lookup through it cannot recurse back into the allocator.
struct MallocFreeHookState {
    MallocFreeHook* hook = nullptr;
};
inline MallocFreeHook*& malloc_free_hook() FL_NO_EXCEPT {
    return fl::Singleton<MallocFreeHookState>::instance().hook;
}

int& tls_reintrancy_count() FL_NO_EXCEPT {
    return SingletonThreadLocal<int>::instance();
}

struct MemoryGuard {
    int& reintrancy_count;
    MemoryGuard() FL_NO_EXCEPT : reintrancy_count(tls_reintrancy_count()) {
        reintrancy_count++;
    }
    ~MemoryGuard() FL_NO_EXCEPT {
        reintrancy_count--;
    }
    bool enabled() const FL_NO_EXCEPT {
        return reintrancy_count <= 1;
    }
};

// Force early initialization of thread-local storage to avoid
// static initialization order issues on macOS. The ThreadLocal<int>
// uses pthread_setspecific which calls operator new during first access.
// If the first access happens during a memory allocation callback, we get
// recursion. By initializing during static construction, we ensure the
// ThreadLocal is ready before any test code runs.
void init_tls_reentrancy() FL_NO_EXCEPT {
    (void)tls_reintrancy_count();
}

// FL_LINT_ALLOW_GLOBAL(FASTLED_TESTING only, never in firmware: must run before any allocation hook, or the first thread-local access allocates and recurses)
FL_INIT(allocator_init_wrapper, init_tls_reentrancy)

#endif

} // namespace

#if defined(FASTLED_TESTING)
void SetMallocFreeHook(MallocFreeHook* hook) FL_NO_EXCEPT {
    // Pre-initialize reentrancy counter to avoid recursive malloc during first hook call.
    // On macOS, ThreadLocal uses pthread_setspecific which calls operator new,
    // triggering recursive Malloc() that would corrupt the reentrancy counter.
    (void)tls_reintrancy_count();

    malloc_free_hook() = hook;
}

void ClearMallocFreeHook() FL_NO_EXCEPT {
    malloc_free_hook() = nullptr;
}
#endif

void SetPSRamAllocator(void *(*alloc)(fl::size), void (*free)(void *)) FL_NO_EXCEPT {
    Alloc = alloc;
    Dealloc = free;
}

void *PSRamAllocate(fl::size size, bool zero) FL_NO_EXCEPT {

    void *ptr = Alloc(size);
    if (ptr && zero) {
        fl::memset(ptr, 0, size);
    }
    
#if defined(FASTLED_TESTING)
    if (malloc_free_hook() && ptr) {
        MemoryGuard allows_hook;
        if (allows_hook.enabled()) {
            malloc_free_hook()->onMalloc(ptr, size);
        }
    }
#endif
    
    return ptr;
}

void PSRamDeallocate(void *ptr) FL_NO_EXCEPT {
#if defined(FASTLED_TESTING)
    if (malloc_free_hook() && ptr) {
        // malloc_free_hook()->onFree(ptr);
        MemoryGuard allows_hook;
        if (allows_hook.enabled()) {
            malloc_free_hook()->onFree(ptr);
        }
    }
#endif
    
    Dealloc(ptr);
}

void* Malloc(fl::size size) FL_NO_EXCEPT {
    void* ptr = Alloc(size); 
    
#if defined(FASTLED_TESTING)
    if (malloc_free_hook() && ptr) {
        MemoryGuard allows_hook;    
        if (allows_hook.enabled()) {
            malloc_free_hook()->onMalloc(ptr, size);
        }
    }
#endif
    
    return ptr;
}

void Free(void *ptr) FL_NO_EXCEPT {
#if defined(FASTLED_TESTING)
    if (malloc_free_hook() && ptr) {
        MemoryGuard allows_hook;
        if (allows_hook.enabled()) {
            malloc_free_hook()->onFree(ptr);
        }
    }
#endif

    Dealloc(ptr);
}

#ifdef FL_IS_ESP32
// ESP32-specific memory allocation for RMT buffer pooling
// These functions provide direct access to specific memory regions for performance

void* InternalAlloc(fl::size size) {
    // MALLOC_CAP_INTERNAL: Internal DRAM (fast, not in PSRAM)
    // MALLOC_CAP_8BIT: Ensure byte-accessible memory
    void* ptr = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (ptr) {
        fl::memset(ptr, 0, size);  // Zero-initialize
    }
    return ptr;
}

void* InternalRealloc(void* ptr, fl::size size) {
    // Realloc in internal DRAM - may relocate or expand in-place
    void* new_ptr = heap_caps_realloc(ptr, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

    // Zero-initialize any newly allocated bytes (if expanded)
    // Note: heap_caps_realloc preserves existing data, we only zero new space
    // This is best-effort - we don't track old size, so we can't selectively zero
    // For safety, caller should manage initialization if needed

    return new_ptr;
}

void InternalFree(void* ptr) {
    heap_caps_free(ptr);
}

void* DMAAlloc(fl::size size) {
    // MALLOC_CAP_DMA: DMA-capable memory (limited on ESP32)
    // MALLOC_CAP_INTERNAL: Must be in internal SRAM (not PSRAM) for most DMA
    //
    // CRITICAL: Use 64-byte aligned allocation for cache coherency
    // ESP32-S3/C3/C6/H2 have data cache with 64-byte cache lines.
    // Without alignment, esp_cache_msync() may not flush/invalidate correctly,
    // causing DMA to read stale cached data.
    //
    // Round size up to 64-byte multiple for proper cache line alignment
    fl::size aligned_size = ((size + 63) / 64) * 64;

#if ESP_IDF_VERSION_4_OR_HIGHER
    // heap_caps_aligned_alloc is available in ESP-IDF v4.0+
    void* ptr = heap_caps_aligned_alloc(64, aligned_size, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
#else
    // ESP-IDF v3.x fallback: use regular allocation (no alignment guarantee)
    void* ptr = heap_caps_malloc(aligned_size, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
#endif
    if (ptr) {
        fl::memset(ptr, 0, aligned_size);  // Zero-initialize full aligned buffer
    }
    return ptr;
}

void DMAFree(void* ptr) {
    heap_caps_free(ptr);
}
#endif

namespace detail {

// Process-wide SlabAllocator registry.
// Ensures all DLLs share the same SlabAllocator for a given (block_size, slab_size).
// State lives inside a Singleton so `--gc-sections` can drop the 64-entry table
// (~1.5 KB `.bss`) when no slab allocator is ever created (FastLED#3481).
namespace {
    struct SlabRegistryEntry {
        fl::size block_size;
        fl::size slab_size;
        void* allocator;
    };
    struct SlabRegistryState {
        static constexpr int MAX = 64;
        SlabRegistryEntry entries[MAX]{};
        int count = 0;
    };
    inline SlabRegistryState& slab_registry_state() FL_NO_EXCEPT {
        return fl::Singleton<SlabRegistryState>::instance();
    }
} // anonymous namespace

void* slab_allocator_registry_get(fl::size block_size, fl::size slab_size) FL_NO_EXCEPT {
    auto& s = slab_registry_state();
    for (int i = 0; i < s.count; i++) {
        if (s.entries[i].block_size == block_size &&
            s.entries[i].slab_size == slab_size) {
            return s.entries[i].allocator;
        }
    }
    return nullptr;
}

void slab_allocator_registry_set(fl::size block_size, fl::size slab_size, void* allocator) FL_NO_EXCEPT {
    auto& s = slab_registry_state();
    // Check if already registered (update)
    for (int i = 0; i < s.count; i++) {
        if (s.entries[i].block_size == block_size &&
            s.entries[i].slab_size == slab_size) {
            s.entries[i].allocator = allocator;
            return;
        }
    }
    // Add new entry
    if (s.count < SlabRegistryState::MAX) {
        s.entries[s.count++] = {block_size, slab_size, allocator};
    }
}

} // namespace detail

} // namespace fl
