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
// Refuses the method table's growth while the small per-method objects succeed.
// Binds until a name is missing and returns that index, or -1.
template <class Bind> int bindUntilRefused(fl::Rpc &rpc, Bind bind) {
    for (int i = 0; i < 64; ++i) {
        fl::string name = "method";
        name += fl::to_string(i);
        {
            fl_test::MallocBudget budget(0, 256);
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
