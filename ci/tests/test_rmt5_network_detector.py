"""Test RMT5 NetworkDetector esp_netif TCPIP-serialized scans against a minimal host SDK."""

import shutil
from pathlib import Path

import pytest
from running_process import RunningProcess


ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "src/platforms/esp/32/drivers/rmt/rmt_5/network_detector.cpp.hpp"

SDK = r"""
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#define FASTLED_RMT5 1
#define SOC_WIFI_SUPPORTED 1
#define SOC_EMAC_SUPPORTED 1
#define SOC_BT_SUPPORTED 0
#define FL_NO_EXCEPT noexcept
#define FL_EXTERN_C_BEGIN extern "C" {
#define FL_EXTERN_C_END }
#define FL_LINK_WEAK __attribute__((weak))

using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
constexpr esp_err_t ESP_FAIL = -1;

struct esp_netif_t {
    const char* key;
    const char* desc;
    bool up;
    uint32_t ip;
};

struct esp_ip4_addr_t {
    uint32_t addr;
};

struct esp_netif_ip_info_t {
    esp_ip4_addr_t ip;
};

using esp_netif_callback_fn = esp_err_t (*)(void* ctx);

static uint32_t g_now_ms = 0;

namespace fl {
using u32 = uint32_t;
using std::strcmp;
using std::strstr;
class NetworkDetector {
public:
    static bool isWiFiActive() FL_NO_EXCEPT;
    static bool isWiFiConnected() FL_NO_EXCEPT;
    static bool isEthernetActive() FL_NO_EXCEPT;
    static bool isEthernetConnected() FL_NO_EXCEPT;
    static bool isBluetoothActive() FL_NO_EXCEPT;
    static bool isAnyNetworkActive() FL_NO_EXCEPT;
    static bool isAnyNetworkConnected() FL_NO_EXCEPT;
};
inline u32 millis() FL_NO_EXCEPT { return g_now_ms; }
enum memory_order { memory_order_relaxed };
// Mirrors the non-multithreaded fl::atomic_u32 fallback.
class atomic_u32 {
public:
    constexpr atomic_u32(u32 v) FL_NO_EXCEPT : mValue(v) {}
    u32 load(memory_order) const FL_NO_EXCEPT { return mValue; }
    void store(u32 v, memory_order) FL_NO_EXCEPT { mValue = v; }
private:
    u32 mValue;
};
}  // namespace fl

#if TEST_WITH_NETIF
static std::vector<esp_netif_t*> g_netifs;
static bool g_in_tcpip = false;
static int g_tcpip_calls = 0;
static int g_unsafe_calls_outside_tcpip = 0;
static esp_err_t g_tcpip_result = ESP_OK;
#endif  // TEST_WITH_NETIF
"""

HARNESS = r"""
#if TEST_WITH_NETIF
extern "C" {

size_t esp_netif_get_nr_of_ifs(void) {
    return g_netifs.size();
}

esp_err_t esp_netif_tcpip_exec(esp_netif_callback_fn fn, void* ctx) {
    ++g_tcpip_calls;
    if (g_tcpip_result != ESP_OK) {
        return g_tcpip_result;
    }
    g_in_tcpip = true;
    const esp_err_t err = fn(ctx);
    g_in_tcpip = false;
    return err;
}

esp_netif_t* esp_netif_next_unsafe(esp_netif_t* netif) {
    if (!g_in_tcpip) {
        ++g_unsafe_calls_outside_tcpip;
    }
    if (g_netifs.empty()) {
        return nullptr;
    }
    if (netif == nullptr) {
        return g_netifs[0];
    }
    for (size_t i = 0; i + 1 < g_netifs.size(); ++i) {
        if (g_netifs[i] == netif) {
            return g_netifs[i + 1];
        }
    }
    return nullptr;
}

esp_netif_t* esp_netif_get_handle_from_ifkey(const char* if_key) {
    if (!g_in_tcpip) {
        ++g_unsafe_calls_outside_tcpip;
    }
    for (esp_netif_t* n : g_netifs) {
        if (n->key != nullptr && std::strcmp(n->key, if_key) == 0) {
            return n;
        }
    }
    return nullptr;
}

const char* esp_netif_get_desc(esp_netif_t* netif) {
    if (!g_in_tcpip) {
        ++g_unsafe_calls_outside_tcpip;
    }
    return netif->desc;
}

const char* esp_netif_get_ifkey(esp_netif_t* netif) {
    if (!g_in_tcpip) {
        ++g_unsafe_calls_outside_tcpip;
    }
    return netif->key;
}

bool esp_netif_is_netif_up(esp_netif_t* netif) {
    if (!g_in_tcpip) {
        ++g_unsafe_calls_outside_tcpip;
    }
    return netif->up;
}

esp_err_t esp_netif_get_ip_info(esp_netif_t* netif, esp_netif_ip_info_t* ip_info) {
    if (!g_in_tcpip) {
        ++g_unsafe_calls_outside_tcpip;
    }
    ip_info->ip.addr = netif->ip;
    return ESP_OK;
}

}  // extern "C"
#endif  // TEST_WITH_NETIF

#define REQUIRE(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); return 1; \
} } while (false)

int main() {
#if !TEST_WITH_NETIF
    // Non-network build: all weak esp_netif symbols are null.
    REQUIRE(!fl::NetworkDetector::isWiFiActive());
    REQUIRE(!fl::NetworkDetector::isWiFiConnected());
    REQUIRE(!fl::NetworkDetector::isEthernetActive());
    REQUIRE(!fl::NetworkDetector::isEthernetConnected());
    REQUIRE(!fl::NetworkDetector::isAnyNetworkActive());
    return 0;
#else
    // 1. Zero registered netifs: O(1) fast path never enters esp_netif_tcpip_exec.
    g_netifs.clear();
    g_tcpip_calls = 0;
    g_unsafe_calls_outside_tcpip = 0;
    REQUIRE(!fl::NetworkDetector::isWiFiActive());
    REQUIRE(!fl::NetworkDetector::isWiFiConnected());
    REQUIRE(!fl::NetworkDetector::isEthernetActive());
    REQUIRE(!fl::NetworkDetector::isEthernetConnected());
    REQUIRE(g_tcpip_calls == 0);
    REQUIRE(g_unsafe_calls_outside_tcpip == 0);

    // 2. Ethernet-only interface: Wi-Fi false, Ethernet true, all reads inside tcpip_exec.
    esp_netif_t eth{"ETH_DEF", "eth", true, 0x0A000001u};
    g_netifs = {&eth};
    REQUIRE(!fl::NetworkDetector::isWiFiActive());
    REQUIRE(fl::NetworkDetector::isEthernetActive());
    REQUIRE(fl::NetworkDetector::isEthernetConnected());
    REQUIRE(g_tcpip_calls == 3);
    REQUIRE(g_unsafe_calls_outside_tcpip == 0);

    // 3. Default Wi-Fi key with "ethernet-wifi" desc is still detected as Wi-Fi.
    esp_netif_t sta_weird{"WIFI_STA_DEF", "ethernet-wifi", true, 0xC0A80102u};
    g_netifs = {&sta_weird};
    REQUIRE(fl::NetworkDetector::isWiFiActive());
    REQUIRE(fl::NetworkDetector::isWiFiConnected());
    REQUIRE(g_unsafe_calls_outside_tcpip == 0);

    // 4. Custom non-Ethernet netif detected as Wi-Fi active.
    esp_netif_t custom{"CUSTOM_WIFI", "my_wlan", false, 0u};
    g_netifs = {&eth, &custom};
    REQUIRE(fl::NetworkDetector::isWiFiActive());
    REQUIRE(!fl::NetworkDetector::isWiFiConnected());
    REQUIRE(g_unsafe_calls_outside_tcpip == 0);

    // 5. Failed esp_netif_tcpip_exec fails closed.
    g_tcpip_result = ESP_FAIL;
    REQUIRE(!fl::NetworkDetector::isWiFiActive());
    REQUIRE(!fl::NetworkDetector::isWiFiConnected());
    REQUIRE(!fl::NetworkDetector::isEthernetActive());
    REQUIRE(!fl::NetworkDetector::isEthernetConnected());
    REQUIRE(g_unsafe_calls_outside_tcpip == 0);
    g_tcpip_result = ESP_OK;

    // 6. Steady-state frames reuse the last scan instead of an RPC per frame (#5713).
    esp_netif_t sta{"WIFI_STA_DEF", "sta", true, 0u};
    g_now_ms = 100000;
    g_netifs = {&sta};
    REQUIRE(fl::NetworkDetector::isAnyNetworkActive());
    g_tcpip_calls = 0;
    for (int frame = 0; frame < 10; ++frame) {
        g_now_ms += 16;
        REQUIRE(fl::NetworkDetector::isAnyNetworkActive());
    }
    REQUIRE(g_tcpip_calls == 0);

    // 7. Teardown of the last netif is seen on the next frame, without an RPC.
    g_netifs.clear();
    REQUIRE(!fl::NetworkDetector::isAnyNetworkActive());
    REQUIRE(g_tcpip_calls == 0);

    // 8. Adding or removing a netif rescans on the next frame.
    esp_netif_t eth_down{"ETH_DEF", "eth", false, 0u};
    g_netifs = {&eth_down};
    REQUIRE(!fl::NetworkDetector::isAnyNetworkActive());
    g_netifs = {&eth_down, &sta};
    REQUIRE(fl::NetworkDetector::isAnyNetworkActive());
    g_netifs = {&eth_down};
    REQUIRE(!fl::NetworkDetector::isAnyNetworkActive());

    // 9. Link transitions keep the netif count; the slow refresh catches them.
    eth_down.up = true;
    g_tcpip_calls = 0;
    REQUIRE(!fl::NetworkDetector::isAnyNetworkActive());
    REQUIRE(g_tcpip_calls == 0);
    g_now_ms += 1000;
    REQUIRE(fl::NetworkDetector::isAnyNetworkActive());

    // 10. The refresh interval survives millis() rollover.
    g_now_ms = 0xFFFFFFF0u;
    REQUIRE(fl::NetworkDetector::isAnyNetworkActive());
    g_tcpip_calls = 0;
    g_now_ms = 0x10u;
    REQUIRE(fl::NetworkDetector::isAnyNetworkActive());
    REQUIRE(g_tcpip_calls == 0);
    eth_down.up = false;
    g_now_ms += 1000;
    REQUIRE(!fl::NetworkDetector::isAnyNetworkActive());

    // 11. Swapping one netif for another keeps the count, so the refresh finds it.
    g_netifs = {&sta};
    REQUIRE(!fl::NetworkDetector::isAnyNetworkActive());
    g_now_ms += 1000;
    REQUIRE(fl::NetworkDetector::isAnyNetworkActive());

    // 12. Direct queries are never cached.
    REQUIRE(fl::NetworkDetector::isAnyNetworkActive());
    g_tcpip_calls = 0;
    REQUIRE(fl::NetworkDetector::isWiFiActive());
    REQUIRE(g_tcpip_calls == 1);
    REQUIRE(g_unsafe_calls_outside_tcpip == 0);
    return 0;
#endif
}
"""


@pytest.mark.parametrize("with_netif", [0, 1], ids=["no-netif", "with-netif"])
def test_rmt5_network_detector_tcpip_serialization(
    tmp_path: Path, with_netif: int
) -> None:
    compiler = shutil.which("clang++") or shutil.which("g++")
    if compiler is None:
        pytest.skip("host C++ compiler unavailable")

    (tmp_path / "sdk.h").write_text(SDK, encoding="utf-8")
    stub_headers = [
        "platforms/esp/32/drivers/rmt/rmt_5/network_detector.h",
        "fl/stl/atomic.h",
        "fl/stl/chrono.h",
        "fl/stl/compiler_control.h",
        "fl/stl/cstring.h",
        "fl/stl/noexcept.h",
        "soc/soc_caps.h",
        "esp_err.h",
        "esp_netif.h",
    ]
    for rel in stub_headers:
        p = tmp_path / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text('#include "sdk.h"\n', encoding="utf-8")

    src = tmp_path / "main.cpp"
    src.write_text(f'#include "{SOURCE}"\n' + HARNESS, encoding="utf-8")
    exe = tmp_path / "netif_test.exe"

    RunningProcess.run(
        [
            compiler,
            "-std=c++17",
            "-Wall",
            "-Wextra",
            "-Werror",
            f"-DTEST_WITH_NETIF={with_netif}",
            "-I",
            str(tmp_path),
            str(src),
            "-o",
            str(exe),
        ],
        encoding="utf-8",
        errors="replace",
        check=True,
        timeout=60,
    )

    RunningProcess.run(
        [str(exe)],
        encoding="utf-8",
        errors="replace",
        check=True,
        timeout=30,
    )
