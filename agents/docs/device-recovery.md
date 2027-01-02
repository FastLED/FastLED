# ESP32 Stranded-Device Diagnostics & Fleet Recovery Playbook

When an installed ESP32 controller stops answering `fbuild deploy --ota <name>` (`Link timed out waiting for boot confirmation`), follow this systematic diagnostic and recovery playbook before assuming hardware failure or pulling out a ladder.

## Wi-Fi Credential Sharing Is Opt-In

Sibling devices exchange credentials only when both have the same fleet key
and enable `Options::enable_peer_sharing` (off by default). Unticking a
network's share box protects it against outgoing sharing and incoming
replacement. Use the device's own setup page to recover it.

Use the random 64-hex key from `fbuild` pairing. Link and WifiPortal decode
that key directly. They hash other tokens with SHA-256 and reject tokens
shorter than 20 characters. Length alone cannot prevent offline guessing.
An explicit sketch key takes precedence over Link. Changing the active key
discards handshakes and sessions.

Mesh v2 authenticates the setup AP challenge and encrypts the fixed-size
sibling handoff with ChaCha20-Poly1305. LAN messages use separate keys per
direction. Discovery beacons remain unsigned. SSID control bulletins use
a four-byte HMAC tag with replay and rate limits. SOS can be unsigned.

Mesh v2 has no forward secrecy. Anyone who records a handoff and later
obtains the fleet key can decrypt the recording.

## The Setup Network's Password

A controller with a fleet key protects `FastLED-<Name>-Setup` with WPA2. The
password is derived from the fleet key and is 8 characters long, for example
`8xpvtfka`. It never contains `i`, `l`, `o` or `u`.

- It is the same on every controller in the fleet. Anyone given it once can use
  any setup network in the fleet until the fleet key changes.
- It does not reveal the fleet key.
- Read it with `WifiPortal::copySetupPassword()`. Builds with `FL_LOG_LEVEL` 1 or
  higher also print it on the serial log each time the setup network starts, so
  remove it before sharing a log. Release builds default to `FL_LOG_LEVEL=0` and
  print nothing.
- When the key changes, a running setup network restarts with the new password
  and phones on it must join again.
- Siblings visit only password-protected setup networks. Updating half a fleet
  leaves the other half with open setup networks that are no longer visited.

If the controller cannot read its key storage, it keeps the key it has loaded and
tries again every two seconds. With no key loaded it opens no setup network until a
read works, because it cannot tell whether it has a fleet key. `FL_LOG_LEVEL` 1 or
higher logs the error, and `Snapshot::mKeyUnreadable` is set. If storage never
recovers, flash the controller over USB.

A controller without a fleet key still opens an unprotected setup network. Anyone
nearby can then change its Wi-Fi, and the setup form is sent unencrypted. The
setup page answers on the setup network only, never on the home network. It works
only as `http://192.168.4.1/`: other names redirect there, and changes requested by
another website are refused.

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

Mesh routers like **Eero 6** can drop `255.255.255.255` limited broadcasts between Wi-Fi and wired Ethernet. Bind UDP port `41927` on the host and send a **unicast** `fl_peer` beacon to each candidate Espressif IP. Use your host's LAN IP and a probe name that sorts after the device name in case-sensitive byte order. For example, `zzzProbe` sorts after `bathroom`, while `ZzzProbe` sorts before it.

```json
{"t":"fl_peer","name":"zzzProbe","ip":"<HOST_LAN_IP>","rssi":-50}
```

A paired device can send a `fl_chal` packet naming itself in `from`. This
confirms LAN reachability. Only a fleet member can authenticate the challenge
and complete the session. Silence is inconclusive. A device without a key
will stay silent, and an existing session, capacity limits or backoff can
suppress challenges. Timing depends on how often the sketch calls `portal.poll()`.

## 4. Scan the 2.4 GHz RF Spectrum with an Attached Bench ESP32

If the workstation lacks a Wi-Fi radio, use an attached bench ESP32 (via `fbuild port scan`) to scan **all** 2.4 GHz APs (including hidden BSSIDs, up to 100+ APs in dense apartments). Look for:
- `FastLED-<Name>-Setup` — the stranded controller opened its captive recovery portal (`192.168.4.1`). It is WPA2-protected if the controller has a fleet key.
- `FLB1-S<seq>-<src>-<tag>-0000` — the stranded controller is emitting a time-sliced `SOS_NEED_CREDS` 802.11 bulletin beacon (even when single-SoftAP / no duplicate SSIDs are used).
- Alternate distinct home SSIDs (e.g., `HomeNet-A`, `HomeNet-B`, `IoT-2G`) — verify whether the device could be associated to an isolated/different SSID.

## 5. Cooperative Over-the-Air Recovery Vectors (`fl::net::WifiPortal`)

Modern firmware running `fl::net::WifiPortal` + `fl::net::Link` includes four self-healing layers (tracked in FastLED/FastLED#5895):

1. **Eero 6 / Mesh STA Hygiene**: `WIFI_ALL_CHANNEL_SCAN`, `WIFI_CONNECT_AP_BY_SIGNAL`, `bssid_set=false`, `pmf_cfg={capable=true, required=false}`, `WIFI_PS_NONE`, dual-broadcast (subnet-directed + limited) beacons, and full-spectrum AP scans read one record at a time. A scan reads at most 128 access points on ESP-IDF 5.1 and later, and 18 on 5.0. The rest are dropped.
2. **Zombie-Connected L3 Watchdog (`LinkHealthWatchdog`)**: `fl::net::Link` automatically feeds broker/SNTP poll health into `WifiPortal` via `platforms/esp/32/wifi_sta_lock.h` (and yields STA ownership while the portal/handoff is active). Sustained L3 failure escalates progressively:
   - **Level 1**: BSSID/PMKSA flush + reconnect
   - **Level 2**: Full `esp_wifi_stop()`/`esp_wifi_start()` radio cycle + failover to an alternate distinct saved SSID (`selectAlternateCandidate`)
   - **Level 3**: Open `FastLED-<Name>-Setup` AP + time-sliced `FLB1-S...` SOS bulletin (`SoftApBeaconMux`, strictly inhibited while any phone/sibling is connected).
3. **802.11 SSID Bulletin-Board "Punch-Through" (`FLB1-*`)**:
   - Format (`29` ASCII chars `<= 32` bytes): `FLB1-<O><SSSS>-<NNNN>-<TTTTTTTT>-<AAAA>`
   - Opcodes: `S` (`SOS_NEED_CREDS`), `R` (`CREDS_READY`), `N` (`RECONNECT_NUDGE`), `B` (`BULLETIN_CHECK`).
   - A sibling with the fleet key can call `portal.broadcastBulletin(BulletinOp::RECONNECT_NUDGE, bulletinNodeHash("Bathroom-Hallway"))`. The receiver checks the beacon during background STA scans and can queue a reconnect when roaming is allowed, the portal is quiet, and the cooldown has elapsed.
   - For `BULLETIN_CHECK`, register `portal.onBulletinMessage(...)` on the receiver. The application must handle that opcode in the callback and initiate the desired poll. Neither `WifiPortal` nor `Link` polls automatically in response to the beacon.
4. **Pinned Golden Credentials**: Call `portal.pinNetwork("<PrimarySSID>", true)` so the owner's primary network can never be evicted from the CRC32-verified multi-Wi-Fi NVS table.

## 6. Legacy Pre-`WifiPortal` Stranded Devices

If a controller is running older firmware without `WifiPortal` (e.g., `Link` + `BleWifi` only) and fails to appear on LAN or 2.4 GHz Wi-Fi after a power cycle:
- From a nearby phone or bench ESP32, scan for the `BleWifi` GATT service `f1ed0001-35b9-4e6c-8a72-6f7772696e67` (`FL_BLE_WIFI_SERVICE_UUID`). Connect to read the `STATUS` JSON and push working 2.4 GHz credentials.
- If neither BLE nor Wi-Fi recovers, USB-flash the latest `WifiPortal` + `Link` firmware once via `fbuild deploy`. Later recovery over the air is not automatic in every case:
  - The firmware must call `WifiPortal::poll()`, and at least one saved network must work. The portal then reconnects and fails over by itself.
  - To get new Wi-Fi credentials from a sibling, both controllers need the same fleet key and `Options::enable_peer_sharing = true` (off by default), both with password-protected setup networks. The sibling must be online, in radio range, and allowed to pass its network on.
  - Otherwise the controller ends by opening its setup network, and a person must join it and enter the Wi-Fi settings.
