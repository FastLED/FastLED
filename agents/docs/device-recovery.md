# ESP32 Stranded-Device Diagnostics & Fleet Recovery Playbook

When an installed ESP32 controller stops answering `fbuild deploy --ota <name>` (`Link timed out waiting for boot confirmation`), follow this systematic diagnostic and recovery playbook before assuming hardware failure or pulling out a ladder.

## 1. Confirm Fleet Inventory on FastLED Link

Check paired device names via `fbuild`:

```bash
uv run fbuild link list
```

`POST https://fastled.dev/api/link/devices` lists every controller paired to the signed-in owner. A timeout on `fbuild deploy --ota <name>` means the controller did not poll and confirm the offered firmware SHA-256 within 180 s (either offline, stuck in SNTP, or zombie L2-connected / L3-dead).

## 2. Sweep the Local Subnet for Espressif MACs

Even if a workstation has wired Ethernet only (no Wi-Fi/BLE NIC), ping-sweep the LAN subnet and inspect ARP neighbors for Espressif OUIs (`8c:bf:ea`, `24:6e:96`, `54:32:04`, `58:8a:5a`, `dc:da:0c`, `d8:3b:da`, `30:c6:f7`, `34:85:18`, `40:4c:ca`, `48:27:e2`, `64:e8:33`, `70:04:1d`, `7c:df:a1`, `80:65:99`, `94:a9:90`, `98:3d:ae`, `a0:85:e3`, `b4:3a:45`, `c0:4e:30`, `cc:ba:97`, `e4:b0:63`, `ec:da:3b`, `f0:9e:9e`, `f4:12:fa`):

```bash
ip neigh show | grep -v FAILED
```

## 3. Identify Online `WifiPortal` Nodes via Unicast UDP/41927

Mesh routers like **Eero 6** often drop `255.255.255.255` limited broadcasts between Wi-Fi and wired Ethernet. Bind UDP port `41927` on the host and send a **unicast** `fl_peer` beacon with a lexically higher name (`"ZzzProbe"`) and your host's LAN IP to each candidate Espressif IP:

```json
{"t":"fl_peer","name":"ZzzProbe","ip":"<HOST_LAN_IP>","rssi":-50}
```

Any online node running `fl::net::WifiPortal` replies within ~10 ms with a `fl_chal` packet carrying `"from":"<DeviceName>"`, confirming both its identity and live LAN reachability.

## 4. Scan the 2.4 GHz RF Spectrum with an Attached Bench ESP32

If the workstation lacks a Wi-Fi radio, use an attached bench ESP32 (via `fbuild port scan`) to scan **all** 2.4 GHz APs (including hidden BSSIDs, up to 100+ APs in dense apartments). Look for:
- `FastLED-<Name>-Setup` — the stranded controller opened its captive recovery portal (`192.168.4.1`).
- `FLB1-S<seq>-<src>-<tag>-0000` — the stranded controller is emitting a time-sliced `SOS_NEED_CREDS` 802.11 bulletin beacon (even when single-SoftAP / no duplicate SSIDs are used).
- Alternate distinct home SSIDs (e.g., `HomeNet-A`, `HomeNet-B`, `IoT-2G`) — verify whether the device could be associated to an isolated/different SSID.

## 5. Cooperative Over-the-Air Recovery Vectors (`fl::net::WifiPortal`)

Modern firmware running `fl::net::WifiPortal` + `fl::net::Link` includes four self-healing layers (tracked in FastLED/FastLED#5895):

1. **Eero 6 / Mesh STA Hygiene**: `WIFI_ALL_CHANNEL_SCAN`, `WIFI_CONNECT_AP_BY_SIGNAL`, `bssid_set=false`, `pmf_cfg={capable=true, required=false}`, `WIFI_PS_NONE`, dual-broadcast (subnet-directed + limited) beacons, and streaming full-spectrum AP scans (`esp_wifi_scan_get_ap_record`) that never truncate dense 80+ AP environments.
2. **Zombie-Connected L3 Watchdog (`LinkHealthWatchdog`)**: `fl::net::Link` automatically feeds broker/SNTP poll health into `WifiPortal` via `platforms/esp/32/wifi_sta_lock.h` (and yields STA ownership while the portal/handoff is active). Sustained L3 failure escalates progressively:
   - **Level 1**: BSSID/PMKSA flush + reconnect
   - **Level 2**: Full `esp_wifi_stop()`/`esp_wifi_start()` radio cycle + failover to an alternate distinct saved SSID (`selectAlternateCandidate`)
   - **Level 3**: Open `FastLED-<Name>-Setup` AP + time-sliced `FLB1-S...` SOS bulletin (`SoftApBeaconMux`, strictly inhibited while any phone/sibling is connected).
3. **802.11 SSID Bulletin-Board "Punch-Through" (`FLB1-*`)**:
   - Format (`29` ASCII chars `<= 32` bytes): `FLB1-<O><SSSS>-<NNNN>-<TTTTTTTT>-<AAAA>`
   - Opcodes: `S` (`SOS_NEED_CREDS`), `R` (`CREDS_READY`), `N` (`RECONNECT_NUDGE`), `B` (`BULLETIN_CHECK`).
   - Any fleet sibling can call `portal.broadcastBulletin(BulletinOp::RECONNECT_NUDGE, bulletinNodeHash("Bathroom-Hallway"))` or `BulletinOp::BULLETIN_CHECK`. Stranded nodes receive the 802.11 beacon during non-blocking background STA scans **without disconnecting**, verify the 256-bit fleet-key rotating-XOR + MurmurHash3 signature, and immediately flush BSSID/roam or poll their bulletin board.
4. **Pinned Golden Credentials**: Call `portal.pinNetwork("<PrimarySSID>", true)` so the owner's primary network can never be evicted from the CRC32-verified multi-Wi-Fi NVS table.

## 6. Legacy Pre-`WifiPortal` Stranded Devices

If a controller is running older firmware without `WifiPortal` (e.g., `Link` + `BleWifi` only) and fails to appear on LAN or 2.4 GHz Wi-Fi after a power cycle:
- Check for its BLE `BleWifi` advertisement (`FastLED-*` or device name, GATT service `4f617374-4c45-4457-6946-6950-726f7630`) from a phone or bench ESP32 near the installation to read its `STATUS` JSON and push working 2.4 GHz credentials.
- If neither BLE nor Wi-Fi recovers, USB-flash the latest `WifiPortal` + `Link` firmware once via `fbuild deploy`; all future recovery then works autonomously over the air.
