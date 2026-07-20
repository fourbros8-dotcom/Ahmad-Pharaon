# ESP32 Universal Wi-Fi Packet Sniffer + Python Dashboard

An ESP32 runs in **promiscuous (monitor) mode**, hops across Wi-Fi channels,
and captures 802.11 frames from **every network in range**. It tracks each
device that transmits, correlates devices to the network (SSID) they are
associated with, counts packets and the live packet rate, extracts the
readable parts of packet content, and POSTs everything as JSON to a **Python /
Flask dashboard** you can open in a browser.

```
  ┌────────────┐   Wi-Fi frames    ┌──────────────┐   HTTP POST (JSON)   ┌────────────────┐
  │  Devices   │ ────────────────► │    ESP32     │ ───────────────────► │  Flask server  │
  │  & APs in  │   (promiscuous)   │   sniffer    │   /api/network-data  │  + live web    │
  │   range    │                   │              │                      │   dashboard    │
  └────────────┘                   └──────────────┘                      └────────────────┘
```

## Contents

| Path | What it is |
|------|------------|
| `esp32_sniffer/esp32_sniffer.ino` | ESP32 firmware (Arduino IDE / arduino-esp32 core) |
| **`server/standalone_dashboard.py`** | **Zero-install dashboard — pure Python standard library, just paste into PyCharm and Run** |
| `server/app.py` | Same dashboard as a Flask app (needs `pip install flask`) |
| `server/templates/index.html` | Dashboard template used by the Flask version |
| `server/requirements.txt` | Python dependencies (Flask version only) |

---

## Important: about "extracting the Wi-Fi password"

**A packet sniffer cannot recover a network's Wi-Fi password — and this project
does not attempt to.** This is a hard technical fact, not a limitation of the
code:

- WPA/WPA2/WPA3 passphrases are **never transmitted over the air**. When a
  device joins a network it proves it knows the passphrase through a
  cryptographic **4-way handshake** using *derived* keys. The password itself
  never appears in any captured frame, so there is nothing for a sniffer to
  read.
- The only way to recover a PSK is an **offline dictionary/brute-force attack
  against a captured handshake**, which is a cracking attack that is only legal
  on a network you own or are explicitly authorized to test. This project does
  not do that.

What the project **does** do legitimately is show **which SSID each device is
associated with** — by matching the BSSID a device talks to against the SSIDs
advertised in nearby beacon/probe-response frames. That is the useful
"which network is this on" information, and it needs no password.

Also note: on WPA2/WPA3 networks the **data payload is encrypted**, so the
"content preview" only shows meaningful bytes for open networks and unencrypted
management frames. Encrypted payloads simply appear as ciphertext.

> ⚖️ **Only run this on networks and devices you own or are authorized to
> monitor.** Passive interception of third-party traffic is illegal in many
> jurisdictions.

---

## Part 1 — Flash the ESP32

1. Install the **Arduino IDE** and the **esp32 board package**
   (Boards Manager → search "esp32" by Espressif).
2. Open `esp32_sniffer/esp32_sniffer.ino`.
3. Edit the **CONFIG** section at the top (only three lines):
   - `ssid` + `password` → a normal **WPA2 Wi-Fi name and password**
     (no username / no WPA2-Enterprise).
   - `serverURL` → `http://<PC_LAN_IP>:8000/api/network-data`
     (the LAN IP of the machine running the Python dashboard — **not**
     `localhost` — and the port the dashboard printed, default `8000`).
4. Select your board (e.g. *ESP32 Dev Module*) and the correct COM port,
   then **Upload**.
5. Open the **Serial Monitor at 115200 baud** to watch it sniff and upload.

**Does it need the internet?** No. The ESP32 only has to be on the **same local
Wi-Fi as the PC** running the dashboard, so it can hand over the data. That
network needs no internet access — a home router with the internet unplugged, a
phone hotspot, or a hotspot shared by your PC all work.

**How it works:** the ESP32 has a single radio, so it cannot sniff and stay
connected to Wi-Fi at the same time. It sniffs and channel-hops for ~15
seconds, then briefly pauses sniffing, connects, uploads the JSON, disconnects,
and resumes. This is the fix for the original sketch, which tried to do both at
once and re-initialised Wi-Fi twice.

### Key fixes vs. the original sketch
- Removed the duplicate `esp_wifi_init()` (the stack is already initialised by
  `WiFi.mode()`), which previously broke promiscuous mode.
- Correct 802.11 frame-control parsing (type/subtype were read from the wrong
  byte before).
- Proper **ToDS/FromDS** handling so the real station vs. BSSID is identified
  in data frames.
- SSID extraction from beacon/probe frames + device→SSID correlation.
- Live **packets-per-second** calculation and per-device mgmt/data/ctrl counts.
- Recent-packet ring buffer with a hex content preview.
- Clean sniff⇄upload time-sharing so uploads actually succeed.

---

## Part 2 — Run the Python dashboard in PyCharm

### Option A (recommended): zero-install, nothing to download

1. In PyCharm create any new project (or open an empty one).
2. Create a new Python file and **paste the whole contents of
   `server/standalone_dashboard.py`** into it (or just open that file).
3. Press **Run** (Shift + F10). It uses only Python's standard library, so
   there is nothing to `pip install`. It listens on `0.0.0.0:5000`.
4. Find your machine's LAN IP (`ipconfig` on Windows, `ip addr` / `ifconfig`
   on macOS/Linux) and make sure the ESP32's `serverURL` points to it.
5. Open **http://localhost:5000** in a browser.

### Option B: Flask version

1. In PyCharm: **Open** the `server` folder as a project.
2. Let PyCharm create a virtualenv, then `pip install -r requirements.txt`.
3. Run `app.py` (**Shift + F10**), then open **http://localhost:5000**.

Both versions expose the exact same endpoints and dashboard, so the ESP32
firmware works with either one unchanged.

The dashboard auto-refreshes ~every 1.5 s and shows:
- **Packets/second** (live rate) and **total packets**
- A **packet-rate sparkline**
- **Devices** table: MAC, vendor, the SSID it's connected to, BSSID, channel,
  RSSI, packet count, and mgmt/data/ctrl breakdown
- **Access points** table: SSID, BSSID, channel, RSSI, packets
- **Recent packets** with a hex content preview

### Quick test without hardware
You can confirm the server works before the ESP32 is ready by POSTing a sample
snapshot:
```bash
curl -X POST http://localhost:5000/api/network-data \
  -H "Content-Type: application/json" \
  -d '{"total_packets":1234,"packets_per_second":42.5,"current_channel":6,
       "device_count":1,"ap_count":1,
       "devices":[{"mac":"AA:BB:CC:11:22:33","vendor":"Apple",
         "connected_ssid":"HomeNet","bssid":"DE:AD:BE:EF:00:01",
         "totalPackets":320,"mgmt":10,"data":300,"ctrl":10,
         "rssi":-55,"channel":6}],
       "access_points":[{"bssid":"DE:AD:BE:EF:00:01","ssid":"HomeNet",
         "channel":6,"rssi":-50,"packets":100}],
       "recent_packets":[]}'
```
Then refresh the dashboard.

---

## Troubleshooting

| Symptom | Fix |
|---------|-----|
| `Address already in use` on the server | Port is taken (on macOS, AirPlay Receiver uses 5000/7000). The standalone server defaults to **8000**; change `PORT` if needed and match it in `serverURL`. |
| ESP32 uploads fail | Use the PC's **LAN IP** in `serverURL`, not `localhost`, and the right port (default `8000`). Make sure the PC firewall allows inbound TCP on that port. |
| ESP32 "Could not connect to upload network" | Check `ssid`/`password` are exactly right, and that the PC is joined to that same Wi-Fi. No internet is required, just the shared network. |
| Dashboard stays "waiting for data" | Confirm the ESP32 Serial Monitor shows `Upload OK, HTTP 200`. PC and ESP32 must be on the same network the ESP32 uploads through. |
| Few/no devices seen | Modern devices randomise MACs and much traffic is on 5 GHz, which the ESP32's 2.4 GHz radio can't hear. This is expected. |
