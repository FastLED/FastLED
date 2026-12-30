"""Verify UUID synchronization and basic structure of tools/ble_wifi_setup.html."""

import re
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
PROTOCOL_H = ROOT / "src/fl/net/ble_wifi/protocol.h"
SETUP_HTML = ROOT / "tools/ble_wifi_setup.html"

UUID_NAMES = (
    ("FL_BLE_WIFI_SERVICE_UUID", "SERVICE_UUID"),
    ("FL_BLE_WIFI_CHAR_STATUS_UUID", "CHAR_STATUS_UUID"),
    ("FL_BLE_WIFI_CHAR_CONFIG_UUID", "CHAR_CONFIG_UUID"),
    ("FL_BLE_WIFI_CHAR_SCAN_UUID", "CHAR_SCAN_UUID"),
    ("FL_BLE_WIFI_CHAR_CONTROL_UUID", "CHAR_CONTROL_UUID"),
)


def _extract_define(text: str, macro: str) -> str:
    m = re.search(rf'#define\s+{re.escape(macro)}\s+"([0-9a-fA-F-]+)"', text)
    assert m is not None, f"Missing {macro} in {PROTOCOL_H}"
    return m.group(1).lower()


def _extract_js_const(text: str, name: str) -> str:
    m = re.search(rf'const\s+{re.escape(name)}\s*=\s*"([0-9a-fA-F-]+)"', text)
    assert m is not None, f"Missing {name} in {SETUP_HTML}"
    return m.group(1).lower()


def test_ble_wifi_html_uuids_match_cpp_protocol() -> None:
    proto_text = PROTOCOL_H.read_text(encoding="utf-8")
    html_text = SETUP_HTML.read_text(encoding="utf-8")

    for cpp_macro, js_const in UUID_NAMES:
        cpp_uuid = _extract_define(proto_text, cpp_macro)
        js_uuid = _extract_js_const(html_text, js_const)
        assert cpp_uuid == js_uuid, (
            f"UUID mismatch between {cpp_macro} ({cpp_uuid}) and {js_const} ({js_uuid})"
        )


def test_ble_wifi_html_is_self_contained_single_page() -> None:
    html_text = SETUP_HTML.read_text(encoding="utf-8")
    assert "<!doctype html>" in html_text.lower()
    assert "navigator.bluetooth.requestDevice" in html_text
    # No external CDN script/stylesheet dependencies
    assert not re.search(r"<script[^>]+src=", html_text, re.IGNORECASE)
    assert not re.search(r"<link[^>]+href=", html_text, re.IGNORECASE)
