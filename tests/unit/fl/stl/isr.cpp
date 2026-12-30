/*
  Test: Cross-Platform ISR API
  -----------------------------
  Tests the fl::isr API for timer-based interrupt handling.

  License: MIT (FastLED)
*/

#define FASTLED_INTERNAL
#include "fl/stl/isr.h"
#include "fl/stl/atomic.h"
#include "fl/stl/thread.h"
#include "test.h"
#include "platforms/stub/isr_stub.hpp"

FL_TEST_FILE(FL_FILEPATH) {

using namespace fl;
// Test counters
static fl::atomic<int> g_isr_call_count{0};
static fl::atomic<uint32_t> g_isr_user_data_value{0};

// =============================================================================
// Helper Functions for Timing-Dependent Tests
// =============================================================================

// Wait for a condition to become true with timeout using condition variables
// This is more efficient and reliable than sleep polling under heavy load
// Returns true if condition met, false if timeout
template<typename Predicate>
static bool wait_for_condition(Predicate pred, std::chrono::milliseconds timeout) { // okay std namespace
    if (pred()) {
        return true;  // Already satisfied
    }

    // Get access to the test synchronization primitives from the timer manager
    auto& manager = fl::isr::TimerThreadManager::instance();
    fl::unique_lock<fl::mutex> lock(manager.get_test_sync_mutex());

    auto deadline = std::chrono::steady_clock::now() + timeout; // okay std namespace

    while (!pred()) {
        auto now = std::chrono::steady_clock::now(); // okay std namespace
        if (now >= deadline) {
            return false;  // Timeout
        }

        // Wait on condition variable with remaining timeout
        // This will be notified whenever an ISR executes
        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now); // okay std namespace
        manager.get_test_sync_cv().wait_for(lock, remaining);
    }

    return true;  // Condition met
}

// =============================================================================
// Test Handlers
// =============================================================================

static void test_isr_handler(void* user_data) {
    ++g_isr_call_count;
    if (user_data) {
        uint32_t* value = static_cast<uint32_t*>(user_data);
        g_isr_user_data_value = *value;
    }
}

// =============================================================================
// Test Cases
// =============================================================================

FL_TEST_CASE("fl::isr::handle is constant-initialized (#5785)") {
    // Compile-time check: a namespace-scope handle must not need startup code.
    static constexpr fl::isr::handle empty;
    FL_STATIC_ASSERT(empty.platform_handle == nullptr, "must be a constant");
    FL_STATIC_ASSERT(empty.handler == nullptr, "must be a constant");
    FL_CHECK_FALSE(empty.is_valid());
}

FL_TEST_CASE("test_isr_platform_info") {
    const char* platform = isr::get_platform_name();
    FL_REQUIRE(platform != nullptr);

    // Just call the functions to verify they exist and don't crash
    (void)isr::get_max_timer_frequency();
    (void)isr::get_min_timer_frequency();
    (void)isr::get_max_priority();
    (void)isr::requires_assembly_handler(1);
    (void)isr::requires_assembly_handler(5);
}

FL_TEST_CASE("test_isr_timer_basic") {
    g_isr_call_count = 0;
    g_isr_user_data_value = 0;

    // Configure a 200 Hz timer (5ms period)
    isr::config config;
    config.handler = test_isr_handler;
    config.user_data = nullptr;
    config.frequency_hz = 200;  // 200 Hz
    config.priority = isr::ISR_PRIORITY_MEDIUM;
    config.flags = isr::ISR_FLAG_IRAM_SAFE;

    isr::handle handle;
    int result = isr::attach_timer_handler(config, &handle);

    FL_REQUIRE(result == 0);
    FL_REQUIRE(handle.is_valid());

    // Wait for at least 2 calls (with 2000ms timeout)
    // Thread creation can be slow on loaded CI systems, so use generous timeout
    bool got_calls = wait_for_condition([](){ return g_isr_call_count.load() >= 2; },
                                        std::chrono::milliseconds(2000)); // okay std namespace
    FL_REQUIRE(got_calls);

    int call_count = g_isr_call_count.load();
    // Should have gotten at least 2 calls
    FL_REQUIRE(call_count >= 2);

    // Detach handler - use release memory order to ensure visibility
    result = isr::detach_handler(handle);
    FL_REQUIRE(result == 0);
    FL_REQUIRE(!handle.is_valid());

    // Capture count immediately after detach
    int final_count = g_isr_call_count.load();

    // Wait up to 15ms to ensure no more ISR calls occur
    // Use condition variable wait to detect any unexpected calls immediately
    auto& manager = fl::isr::TimerThreadManager::instance();
    fl::unique_lock<fl::mutex> lock(manager.get_test_sync_mutex());

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(15); // okay std namespace
    bool spurious_call = false;

    while (std::chrono::steady_clock::now() < deadline) { // okay std namespace
        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>( // okay std namespace
            deadline - std::chrono::steady_clock::now()); // okay std namespace
        if (remaining.count() <= 0) break;

        manager.get_test_sync_cv().wait_for(lock, remaining);

        // Check if count changed (indicating a spurious ISR call after detach)
        if (g_isr_call_count.load() != final_count) {
            spurious_call = true;
            break;
        }
    }
    lock.unlock();

    int count_after_detach = g_isr_call_count.load();
    FL_REQUIRE(!spurious_call);
    FL_REQUIRE(final_count == count_after_detach);
}

FL_TEST_CASE("test_isr_timer_user_data") {
    g_isr_call_count = 0;
    g_isr_user_data_value = 0;

    uint32_t test_value = 0x12345678;

    // Configure timer with user data
    isr::config config;
    config.handler = test_isr_handler;
    config.user_data = &test_value;
    config.frequency_hz = 200;  // 200 Hz
    config.priority = isr::ISR_PRIORITY_LOW;
    config.flags = isr::ISR_FLAG_IRAM_SAFE;

    isr::handle handle;
    int result = isr::attach_timer_handler(config, &handle);

    FL_REQUIRE(result == 0);

    // Wait for user data to be set (generous timeout for loaded systems)
    bool got_user_data = wait_for_condition(
        [test_value](){ return g_isr_user_data_value.load() == test_value; },
        std::chrono::milliseconds(2000)); // okay std namespace

    // Verify user data was passed correctly
    FL_REQUIRE(got_user_data);
    FL_REQUIRE(g_isr_user_data_value.load() == test_value);

    // Cleanup
    result = isr::detach_handler(handle);
    FL_REQUIRE(result == 0);
}

FL_TEST_CASE("test_isr_timer_enable_disable") {
    g_isr_call_count = 0;

    // Configure timer
    isr::config config;
    config.handler = test_isr_handler;
    config.user_data = nullptr;
    config.frequency_hz = 200;  // 200 Hz
    config.priority = isr::ISR_PRIORITY_MEDIUM;
    config.flags = isr::ISR_FLAG_IRAM_SAFE;

    isr::handle handle;
    int result = isr::attach_timer_handler(config, &handle);
    FL_REQUIRE(result == 0);

    // Wait for at least one call (generous timeout for loaded systems)
    bool got_calls = wait_for_condition([](){ return g_isr_call_count.load() > 0; },
                                        std::chrono::milliseconds(2000)); // okay std namespace
    FL_REQUIRE(got_calls);
    int count_before_disable = g_isr_call_count.load();
    FL_REQUIRE(count_before_disable > 0);

    // Disable handler
    result = isr::disable_handler(handle);
    FL_REQUIRE(result == 0);
    FL_REQUIRE(!isr::is_handler_enabled(handle));

    // Wait up to 15ms to ensure count stabilizes (no more ISR calls)
    // Use condition variable to detect any calls immediately
    auto& manager = fl::isr::TimerThreadManager::instance();
    fl::unique_lock<fl::mutex> lock(manager.get_test_sync_mutex());

    int count_after_disable = count_before_disable;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(15); // okay std namespace

    while (std::chrono::steady_clock::now() < deadline) { // okay std namespace
        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>( // okay std namespace
            deadline - std::chrono::steady_clock::now()); // okay std namespace
        if (remaining.count() <= 0) break;

        int current_count = g_isr_call_count.load();
        if (current_count != count_after_disable) {
            count_after_disable = current_count;
            // Count changed, wait a bit more to ensure it stabilizes
            deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(10); // okay std namespace
        }

        manager.get_test_sync_cv().wait_for(lock, remaining);
    }

    // Final stabilized count
    count_after_disable = g_isr_call_count.load();
    lock.unlock();

    // Re-enable handler
    result = isr::enable_handler(handle);
    FL_REQUIRE(result == 0);
    FL_REQUIRE(isr::is_handler_enabled(handle));

    // Wait for at least one new call after re-enabling (generous timeout for loaded systems)
    bool got_new_calls = wait_for_condition(
        [count_after_disable](){ return g_isr_call_count.load() > count_after_disable; },
        std::chrono::milliseconds(2000)); // okay std namespace
    FL_REQUIRE(got_new_calls);
    int count_after_enable = g_isr_call_count.load();
    FL_REQUIRE(count_after_enable > count_after_disable);

    // Cleanup
    result = isr::detach_handler(handle);
    FL_REQUIRE(result == 0);
}

FL_TEST_CASE("test_isr_error_handling") {
    // Test null handler
    isr::config config;
    config.handler = nullptr;  // Invalid
    config.frequency_hz = 100;

    isr::handle handle;
    int result = isr::attach_timer_handler(config, &handle);
    FL_REQUIRE(result != 0);
    FL_REQUIRE(!handle.is_valid());

    // Test zero frequency
    config.handler = test_isr_handler;
    config.frequency_hz = 0;  // Invalid
    result = isr::attach_timer_handler(config, &handle);
    FL_REQUIRE(result != 0);
    FL_REQUIRE(!handle.is_valid());

    // Test invalid handle operations
    isr::handle invalid_handle;
    result = isr::detach_handler(invalid_handle);
    FL_REQUIRE(result != 0);

    result = isr::enable_handler(invalid_handle);
    FL_REQUIRE(result != 0);

    result = isr::disable_handler(invalid_handle);
    FL_REQUIRE(result != 0);

    FL_REQUIRE(!isr::is_handler_enabled(invalid_handle));
}

FL_TEST_CASE("test_interrupts_global_state") {
    // Interrupts should start enabled
    FL_REQUIRE(interruptsEnabled());
    FL_REQUIRE(!interruptsDisabled());

    // Disable interrupts
    interruptsDisable();
    FL_REQUIRE(interruptsDisabled());
    FL_REQUIRE(!interruptsEnabled());

    // Re-enable interrupts
    interruptsEnable();
    FL_REQUIRE(interruptsEnabled());
    FL_REQUIRE(!interruptsDisabled());
}

FL_TEST_CASE("test_interrupts_global_disable_blocks_isr") {
    g_isr_call_count = 0;

    // Ensure interrupts are enabled initially
    interruptsEnable();

    // Configure timer
    isr::config config;
    config.handler = test_isr_handler;
    config.user_data = nullptr;
    config.frequency_hz = 200;  // 200 Hz
    config.priority = isr::ISR_PRIORITY_MEDIUM;
    config.flags = isr::ISR_FLAG_IRAM_SAFE;

    isr::handle handle;
    int result = isr::attach_timer_handler(config, &handle);
    FL_REQUIRE(result == 0);

    // Wait for at least one call to verify timer is firing (generous timeout for loaded systems)
    bool got_calls = wait_for_condition([](){ return g_isr_call_count.load() > 0; },
                                        std::chrono::milliseconds(2000)); // okay std namespace
    FL_REQUIRE(got_calls);
    int count_enabled = g_isr_call_count.load();
    FL_REQUIRE(count_enabled > 0);

    // Globally disable interrupts
    interruptsDisable();
    FL_REQUIRE(interruptsDisabled());

    // Wait up to 15ms to ensure count stabilizes (no more ISR calls)
    // Use condition variable to detect any calls immediately
    auto& manager = fl::isr::TimerThreadManager::instance();
    fl::unique_lock<fl::mutex> lock(manager.get_test_sync_mutex());

    int count_disabled = count_enabled;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(15); // okay std namespace

    while (std::chrono::steady_clock::now() < deadline) { // okay std namespace
        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>( // okay std namespace
            deadline - std::chrono::steady_clock::now()); // okay std namespace
        if (remaining.count() <= 0) break;

        int current_count = g_isr_call_count.load();
        if (current_count != count_disabled) {
            count_disabled = current_count;
            // Count changed, wait a bit more to ensure it stabilizes
            deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(10); // okay std namespace
        }

        manager.get_test_sync_cv().wait_for(lock, remaining);
    }

    // Final stabilized count
    count_disabled = g_isr_call_count.load();
    lock.unlock();

    // Re-enable global interrupts
    interruptsEnable();
    FL_REQUIRE(interruptsEnabled());

    // Wait for at least one new call after re-enabling (generous timeout for loaded systems)
    bool got_new_calls = wait_for_condition(
        [count_disabled](){ return g_isr_call_count.load() > count_disabled; },
        std::chrono::milliseconds(2000)); // okay std namespace
    FL_REQUIRE(got_new_calls);
    int count_reenabled = g_isr_call_count.load();
    FL_REQUIRE(count_reenabled > count_disabled);

    // Cleanup
    result = isr::detach_handler(handle);
    FL_REQUIRE(result == 0);
}

// =============================================================================
// Regression: a handler that is never detached (software PWM) kept the timer
// thread alive after the test, so the runner's dlclose() of the test library
// left the thread executing unmapped code and SIGSEGV'd after a passing run.
FL_TEST_CASE("test_isr_shutdown_stops_thread_with_attached_handler") {
    g_isr_call_count = 0;

    isr::config config;
    config.handler = test_isr_handler;
    config.frequency_hz = 1000;
    config.flags = isr::ISR_FLAG_IRAM_SAFE;

    isr::handle handle;
    FL_REQUIRE(isr::attach_timer_handler(config, &handle) == 0);
    FL_REQUIRE(wait_for_condition([](){ return g_isr_call_count.load() >= 1; },
                                  std::chrono::milliseconds(2000))); // okay std namespace

    auto& manager = fl::isr::TimerThreadManager::instance();
    FL_REQUIRE(manager.is_thread_running());

    fl::isr::stub_shutdown_timer_thread();
    FL_CHECK(!manager.is_thread_running());

    const int count_after_shutdown = g_isr_call_count.load();
    fl::this_thread::sleep_for(fl::chrono::milliseconds(10)); // ok sleep for
    FL_CHECK_EQ(g_isr_call_count.load(), count_after_shutdown);

    // Detaching after shutdown still releases the handle cleanly.
    FL_CHECK_EQ(isr::detach_handler(handle), 0);

    // A restarted worker must observe the live interrupt flag, not its value
    // at startup. Restore interrupts before any fatal assertion.
    interruptsDisable();
    const int result = isr::attach_timer_handler(config, &handle);
    auto fired = [count_after_shutdown](){ return g_isr_call_count.load() > count_after_shutdown; };
    FL_CHECK_FALSE(wait_for_condition(fired, std::chrono::milliseconds(15))); // okay std namespace
    interruptsEnable();
    FL_REQUIRE_EQ(result, 0);
    FL_CHECK(wait_for_condition(fired, std::chrono::milliseconds(2000))); // okay std namespace
    FL_CHECK_EQ(isr::detach_handler(handle), 0);
}

// =============================================================================
// Test Main
// =============================================================================
// Note: setup() and loop() removed - not needed for this test

} // FL_TEST_FILE
