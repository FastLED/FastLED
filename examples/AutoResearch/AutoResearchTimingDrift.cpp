// Cache eviction for the timingDriftTest cold/warm measurement (#5422, #5356).
#include "fl/system/sketch_macros.h"

#if FL_PLATFORM_HAS_LARGE_MEMORY
#include "AutoResearchTimingDrift.h"
#include "fl/stl/isr/critical_section.h"

// The RISC-V targets share a cache for flash code and rodata. S3 has
// separate caches. Invalidate only its executable mapping via ESP-IDF.
#if defined(FL_IS_ESP_32S3) && FL_HAS_INCLUDE("esp_cache.h") // ok platform specific - no core API for S3 I-cache eviction (#5356)
#include "esp_cache.h" // ok platform headers; ok platform specific - only IDF exposes S3 instruction invalidation
#endif
#if defined(FL_IS_ESP_32S3) && defined(ESP_CACHE_MSYNC_FLAG_TYPE_INST) && defined(CONFIG_ESP32S3_INSTRUCTION_CACHE_LINE_SIZE) // ok platform specific - only IDF exposes S3 instruction invalidation
extern "C" {
extern char _text_start[];
extern char _text_end[];
}
#define FL_TIMING_DRIFT_HAS_CACHE_FLUSH 1
#elif defined(FL_IS_ESP_32C6) // ok platform specific - #5422 flash-cache probe; cache eviction has no core API and is meaningful only on flash-XIP RISC-V ESP
#include "esp32c6/rom/cache.h"  // ok platform headers; ok platform specific - ROM Cache_Invalidate_ICache_All() for the #5422 probe, no core equivalent
#define FL_TIMING_DRIFT_HAS_CACHE_FLUSH 1
#elif defined(FL_IS_ESP_32C3) // ok platform specific - #5422 flash-cache probe; cache eviction has no core API and is meaningful only on flash-XIP RISC-V ESP
#include "esp32c3/rom/cache.h"  // ok platform headers; ok platform specific - ROM Cache_Invalidate_ICache_All() for the #5422 probe, no core equivalent
#define FL_TIMING_DRIFT_HAS_CACHE_FLUSH 1
#elif defined(FL_IS_ESP_32H2) // ok platform specific - #5422 flash-cache probe; cache eviction has no core API and is meaningful only on flash-XIP RISC-V ESP
#include "esp32h2/rom/cache.h"  // ok platform headers; ok platform specific - ROM Cache_Invalidate_ICache_All() for the #5422 probe, no core equivalent
#define FL_TIMING_DRIFT_HAS_CACHE_FLUSH 1
#else
#define FL_TIMING_DRIFT_HAS_CACHE_FLUSH 0
#endif

namespace autoresearch {
namespace timing_drift {

/// Invalidate before timing. On S3 the SDK handles synchronization and
/// requires the address and length to be aligned for memory-to-cache sync.
bool evictFlashCache() {
#if FL_TIMING_DRIFT_HAS_CACHE_FLUSH && defined(FL_IS_ESP_32S3) // ok platform specific - core has no split-cache eviction API
    constexpr uintptr_t mask = CONFIG_ESP32S3_INSTRUCTION_CACHE_LINE_SIZE - 1; // ok platform specific - IDF requires its configured I-cache alignment
    const uintptr_t start = reinterpret_cast<uintptr_t>(_text_start) & ~mask;
    const uintptr_t end = (reinterpret_cast<uintptr_t>(_text_end) + mask) & ~mask;
    return esp_cache_msync(reinterpret_cast<void*>(start), end - start, // ok platform specific - only IDF exposes S3 instruction invalidation
                           ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_INST) == ESP_OK; // ok platform specific - IDF instruction invalidation flags
#elif FL_TIMING_DRIFT_HAS_CACHE_FLUSH
    fl::isr::critical_section cs;
    Cache_Invalidate_ICache_All();  // ok platform specific - ROM cache flush for the #5422 probe, no core equivalent
    return true;
#else
    return false;
#endif
}

} // namespace timing_drift
} // namespace autoresearch
#endif // FL_PLATFORM_HAS_LARGE_MEMORY
