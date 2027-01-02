// Combined RPC tests — one test binary for all RPC tests
// ok cpp include
#include "test.h"
#include "tests/unit/fl/remote/rpc/base64.hpp"
#include "tests/unit/fl/remote/rpc/response_send.hpp"
#include "tests/unit/fl/remote/rpc/rpc.hpp"
#include "tests/unit/fl/remote/rpc/runtime_rpc_binding.hpp"
#include "tests/unit/fl/remote/rpc/streaming.hpp"
#include "test_malloc_budget.h"

namespace {
/// While alive, records the largest allocation.
class LargestMalloc {
  public:
    LargestMalloc() FL_NO_EXCEPT {
        state() = 0;
        fl::libc_impl::set_malloc_hook(&LargestMalloc::record);
    }
    ~LargestMalloc() FL_NO_EXCEPT { fl::libc_impl::set_malloc_hook(nullptr); }
    LargestMalloc(const LargestMalloc &) = delete;
    LargestMalloc &operator=(const LargestMalloc &) = delete;
    size_t largest() const FL_NO_EXCEPT { return state(); }

  private:
    static size_t &state() FL_NO_EXCEPT {
        static size_t s = 0;
        return s;
    }
    static bool record(size_t size) FL_NO_EXCEPT {
        if (size > state()) state() = size;
        return true;
    }
};

// Refuses the method table's growth while the small per-method objects succeed.
// Binds until a name is missing and returns that index, or -1.
template <class Bind> int bindUntilRefused(fl::Rpc &rpc, Bind bind) {
    for (int i = 0; i < 64; ++i) {
        fl::string name = "method";
        name += fl::to_string(i);
        {
            fl_test::MallocBudget budget(0, 1024);
            bind(name.c_str());
        }
        if (!rpc.has(name.c_str())) return i;
    }
    return -1;
}

template <class Bind> void checkBindRefusal(Bind bind) {
    fl::Rpc rpc;
    const int refused = bindUntilRefused(rpc, [&](const char *name) { bind(rpc, name); });
    FL_REQUIRE_GT(refused, 0);
    FL_CHECK_EQ(rpc.count(), static_cast<fl::size>(refused));
    FL_CHECK(rpc.has("method0"));
    fl::string name = "method";
    name += fl::to_string(refused);
    bind(rpc, name.c_str());
    FL_CHECK(rpc.has(name.c_str()));

    // With no memory at all, nothing half-built is registered.
    {
        fl_test::MallocBudget deny;
        bind(rpc, "nothing");
    }
    FL_CHECK_FALSE(rpc.has("nothing"));
}
} // namespace

FL_TEST_CASE("Rpc keeps its method table small with many methods #5803") {
    // AutoResearch binds about 120 methods. Empty buckets must not have the
    // size of a whole entry: on an ESP32-C6 that was one block of 96 KB.
    fl::Rpc rpc;
    size_t largest = 0;
    fl::size methods = 0;
    {
        LargestMalloc watch;
        for (int i = 0; i < 120; ++i) {
            fl::string name = "method";
            name += fl::to_string(i);
            rpc.bind(name.c_str(), [i](int value) { return value + i; });
        }
        largest = watch.largest();
        methods = rpc.count();
    }
    FL_CHECK_EQ(methods, 120u);
    FL_CHECK_GT(largest, 0u);
    FL_CHECK_LE(largest, 32u * 1024u);
    for (int i = 0; i < 120; ++i) {
        fl::string name = "method";
        name += fl::to_string(i);
        auto fn = rpc.get<int(int)>(name.c_str());
        FL_REQUIRE(fn.ok());
        FL_CHECK_EQ(fn.value()(1), i + 1);
    }
}

FL_TEST_CASE("Rpc method may unbind or replace itself while it runs #5803") {
    fl::json request = fl::json::parse(
        R"({"jsonrpc":"2.0","id":1,"method":"self","params":[]})");
    fl::json notification = fl::json::parse(
        R"({"jsonrpc":"2.0","method":"self","params":[]})");
    for (bool notify : {false, true}) {
        for (bool replace : {false, true}) {
            fl::Rpc rpc;
            // A capture too large for the inline storage: it lives in the entry.
            fl::string text("a capture that is long enough to be on the heap, "
                            "so that reading it after a free is found");
            fl::string seen;
            rpc.bind("self", [&rpc, &seen, text, replace]() -> int {
                if (replace) {
                    rpc.bind("self", []() -> int { return 2; });
                } else {
                    rpc.unbind("self");
                }
                seen = text;
                return 1;
            });
            if (notify) {
                FL_CHECK_FALSE(rpc.handle_maybe(notification).has_value());
            } else {
                fl::json response = rpc.handle(request);
                FL_CHECK_EQ(response["result"].as_int().value_or(0), 1);
            }
            FL_CHECK_EQ(seen, text);
            FL_CHECK_EQ(rpc.has("self"), replace);
            if (replace) {
                FL_CHECK_EQ(rpc.handle(request)["result"].as_int().value_or(0), 2);
            }
        }
    }
}

FL_TEST_CASE("Rpc async method may unbind itself while it runs #5803") {
    fl::json request = fl::json::parse(
        R"({"jsonrpc":"2.0","id":1,"method":"self","params":[]})");
    fl::string text("a capture that is long enough to be on the heap, "
                    "so that reading it after a free is found");
    fl::string seen;
    fl::Rpc rpc;
    rpc.bindAsync("self", [&rpc, &seen, text](fl::ResponseSend &, const fl::json &) {
        rpc.unbind("self");
        seen = text;
    });
    (void)rpc.handle(request);
    FL_CHECK_EQ(seen, text);
    FL_CHECK_FALSE(rpc.has("self"));
}

FL_TEST_CASE("Rpc keeps the old method if its replacement is refused #5803") {
    fl::json request = fl::json::parse(
        R"({"jsonrpc":"2.0","id":1,"method":"m","params":[]})");
    // Refuse each allocation of the second bind in turn.
    bool replaced = false;
    for (int allowed = 0; allowed < 64 && !replaced; ++allowed) {
        fl::Rpc rpc;
        rpc.bind("m", []() -> int { return 1; });
        bool refused;
        {
            fl_test::MallocBudget budget(allowed);
            rpc.bind("m", []() -> int { return 2; });
            refused = budget.refused();
        }
        FL_CHECK_EQ(rpc.count(), 1u);
        const int result = rpc.handle(request)["result"].as_int().value_or(0);
        FL_CHECK(result == 1 || result == 2);
        FL_CHECK_EQ(rpc.methods().size(), 1u);
        replaced = !refused && result == 2;
    }
    FL_CHECK(replaced);
}

FL_TEST_CASE("Rpc::bind leaves a method it cannot register unbound #5941") {
    checkBindRefusal([](fl::Rpc &rpc, const char *name) {
        rpc.bind(name, [](int value) { return value; });
    });
}

FL_TEST_CASE("Rpc::bindAsync leaves a method it cannot register unbound #5941") {
    checkBindRefusal([](fl::Rpc &rpc, const char *name) {
        rpc.bindAsync(name, [](fl::ResponseSend &, const fl::json &) {});
    });
}

FL_TEST_CASE("Rpc::bindStreaming leaves a method it cannot register unbound #5941") {
    checkBindRefusal([](fl::Rpc &rpc, const char *name) {
        rpc.bindStreaming(name, [](fl::JsonStreamWriter &, const fl::json &, const fl::json &) {});
    });
}

FL_TEST_CASE("Rpc leaves a refused name or handler unbound #5941") {
    fl::string longName("method_");
    for (int i = 0; i < 40; ++i) longName += "0123456789";
    char capture[256] = {};
    fl::Rpc rpc;
    {
        // Refuse the name and the captures, not the small registry objects.
        fl_test::MallocBudget deny(0, 200);
        rpc.bind(longName.c_str(), []() {});
        rpc.bindAsync(longName.c_str(), [](fl::ResponseSend &, const fl::json &) {});
        rpc.bind("big", [capture]() { FL_UNUSED(capture); });
        rpc.bindAsync("bigAsync", [capture](fl::ResponseSend &, const fl::json &) {
            FL_UNUSED(capture);
        });
    }
    FL_CHECK_EQ(rpc.count(), 0u);
    FL_CHECK_FALSE(rpc.has(""));
    FL_CHECK_FALSE(rpc.has("big"));
    FL_CHECK_FALSE(rpc.has("bigAsync"));
    rpc.bindAsync(longName.c_str(), [](fl::ResponseSend &, const fl::json &) {});
    FL_CHECK(rpc.has(longName.c_str()));
}
