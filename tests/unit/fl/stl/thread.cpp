#include "fl/stl/thread.h"
#include "fl/stl/mutex.h"
#include "fl/stl/atomic.h"
#include "fl/stl/algorithm.h"
#include "fl/stl/type_traits.h"
#include "fl/stl/utility.h"
#include "test.h"
#include "fl/stl/move.h"
#include "platforms/stub/mutex_stub_stl.h"

FL_TEST_FILE(FL_FILEPATH) {

FL_TEST_CASE("fl::thread - basic construction and joinable") {
    // Default constructed thread is not joinable
    fl::thread t1;
    FL_REQUIRE(!t1.joinable());

    // Thread with function is joinable
    bool executed = false;
    fl::thread t2([&executed]() {
        executed = true;
    });
    FL_REQUIRE(t2.joinable());
    t2.join();
    FL_REQUIRE(executed);
    FL_REQUIRE(!t2.joinable()); // After join, not joinable
}

FL_TEST_CASE("fl::thread - this_thread::get_id") {
    auto main_id = fl::this_thread::get_id();

    fl::thread::id thread_id;
    fl::thread t([&thread_id]() {
        thread_id = fl::this_thread::get_id();
    });
    t.join();

    // Thread ID should be different from main thread
    // Compare as bool to avoid stringification issues with GCC 14's thread::id operator<<
    bool ids_are_different = (thread_id != main_id);
    FL_REQUIRE(ids_are_different);
}

FL_TEST_CASE("fl::thread - thread with arguments") {
    int result = 0;
    fl::mutex m;

    auto thread_func = [&](int a, int b) {
        fl::unique_lock<fl::mutex> lock(m);
        result = a + b;
    };

    fl::thread t(thread_func, 10, 20);
    t.join();

    FL_REQUIRE(result == 30);
}

FL_TEST_CASE("fl::thread - move semantics") {
    fl::atomic<bool> executed(false);

    fl::thread t1([&executed]() {
        executed.store(true);
    });

    FL_REQUIRE(t1.joinable());

    // Move construct
    fl::thread t2(fl::move(t1));
    FL_REQUIRE(!t1.joinable());
    FL_REQUIRE(t2.joinable());

    t2.join();
    FL_REQUIRE(executed.load());
}

namespace {
// Tells the test that a detached thread is over. As a thread_local, its
// destructor runs after the thread's function and arguments are gone.
struct SignalOnThreadExit {
    fl::atomic<bool>* exited = nullptr;
    ~SignalOnThreadExit() {
        if (exited) {
            exited->store(true);
        }
    }
};
} // anonymous namespace

FL_TEST_CASE("fl::thread - detach") {
    fl::atomic<bool> started(false);
    fl::atomic<bool> exited(false);

    fl::thread t([&started, &exited]() {
        thread_local SignalOnThreadExit at_exit; // ok thread_local - need its destructor
        at_exit.exited = &exited;
        started.store(true);
        // Thread does some work
        for (volatile int i = 0; i < 1000000; ++i) {}
    });

    FL_REQUIRE(t.joinable());
    t.detach();
    FL_REQUIRE(!t.joinable());

    // Wait for the thread to end, not only to start: the runner unloads this
    // library after the last test, and the thread must not run its code then.
    while (!exited.load()) {
        fl::this_thread::yield();
    }
    FL_REQUIRE(started.load());
}

FL_TEST_CASE("fl::thread - hardware_concurrency") {
    unsigned int cores = fl::thread::hardware_concurrency();
    FL_REQUIRE(cores >= 1);
}

FL_TEST_CASE("fl::thread - yield") {
    // Just verify it compiles and runs without crashing
    fl::this_thread::yield();
}

FL_TEST_CASE("fl::thread - multiple threads") {
    constexpr int num_threads = 4;
    constexpr int iterations = 1000;

    fl::atomic<int> counter(0);
    fl::thread threads[num_threads];

    for (int i = 0; i < num_threads; ++i) {
        threads[i] = fl::thread([&counter]() {
            for (int j = 0; j < iterations; ++j) {
                counter.fetch_add(1);
            }
        });
    }

    for (int i = 0; i < num_threads; ++i) {
        threads[i].join();
    }

    FL_REQUIRE(counter.load() == num_threads * iterations);
}

FL_TEST_CASE("fl::thread - thread with mutex synchronization") {
    fl::mutex m;
    int shared_value = 0;
    constexpr int num_increments = 1000;

    fl::thread t1([&]() {
        for (int i = 0; i < num_increments; ++i) {
            fl::unique_lock<fl::mutex> lock(m);
            ++shared_value;
        }
    });

    fl::thread t2([&]() {
        for (int i = 0; i < num_increments; ++i) {
            fl::unique_lock<fl::mutex> lock(m);
            ++shared_value;
        }
    });

    t1.join();
    t2.join();

    FL_REQUIRE(shared_value == 2 * num_increments);
}

} // FL_TEST_FILE
