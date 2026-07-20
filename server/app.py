"""
============================================================================
 ESP32 Packet-Sniffer Dashboard  --  Python / Flask server
============================================================================
 Receives the JSON that the ESP32 firmware POSTs to /api/network-data and
 serves a live web dashboard that shows:

   * total packets captured and the current packets-per-second rate
   * every device (station) seen, with its vendor, RSSI, channel, packet
     counts, and the SSID of the network it is associated with
   * every access point (SSID / BSSID / channel) heard nearby
   * the most recent packets with a hex preview of their content

 Run it in PyCharm:
   1. Open the `server` folder as a project.
   2. Create a virtualenv and `pip install -r requirements.txt`
      (or let PyCharm do it from the requirements file).
   3. Run this file (Shift+F10). It listens on 0.0.0.0:5000.
   4. Put this machine's LAN IP into the ESP32 sketch's `serverURL`
      (e.g. http://192.168.1.50:5000/api/network-data) and open
      http://localhost:5000 in a browser.

 NOTE ON PASSWORDS: this dashboard never shows Wi-Fi passwords because they
 cannot be captured from the air -- see the README for the full explanation.
============================================================================
"""

from collections import deque
from datetime import datetime
from threading import Lock

from flask import Flask, request, jsonify, render_template

app = Flask(__name__)

# ---------------------------------------------------------------------------
# In-memory state. A real deployment would use a database; for a single ESP32
# feeding one dashboard, keeping the latest snapshot in memory is plenty.
# ---------------------------------------------------------------------------
_lock = Lock()

state = {
    "total_packets": 0,
    "packets_per_second": 0.0,
    "current_channel": 0,
    "device_count": 0,
    "ap_count": 0,
    "devices": [],
    "access_points": [],
    "recent_packets": [],
    "last_update": None,
    "last_source_ip": None,
}

# History of (timestamp, total_packets) so we can draw a rate sparkline and
# compute a server-side pps as a sanity check against the device's number.
pps_history = deque(maxlen=60)


@app.route("/api/network-data", methods=["POST"])
def network_data():
    """Endpoint the ESP32 POSTs its JSON snapshot to."""
    payload = request.get_json(force=True, silent=True)
    if payload is None:
        return jsonify({"status": "error", "message": "invalid or empty JSON"}), 400

    now = datetime.now()
    with _lock:
        state["total_packets"]      = payload.get("total_packets", 0)
        state["packets_per_second"] = payload.get("packets_per_second", 0.0)
        state["current_channel"]    = payload.get("current_channel", 0)
        state["devices"]            = payload.get("devices", [])
        state["access_points"]      = payload.get("access_points", [])
        state["recent_packets"]     = payload.get("recent_packets", [])
        state["device_count"]       = payload.get("device_count", len(state["devices"]))
        state["ap_count"]           = payload.get("ap_count", len(state["access_points"]))
        state["last_update"]        = now.strftime("%Y-%m-%d %H:%M:%S")
        state["last_source_ip"]     = request.remote_addr

        pps_history.append({
            "t": now.strftime("%H:%M:%S"),
            "pps": round(float(state["packets_per_second"]), 1),
            "total": state["total_packets"],
        })

    print(f"[{now:%H:%M:%S}] snapshot from {request.remote_addr}: "
          f"{state['device_count']} devices, {state['ap_count']} APs, "
          f"{state['total_packets']} total pkts, "
          f"{state['packets_per_second']} pkt/s")

    return jsonify({"status": "ok"}), 200


@app.route("/api/latest", methods=["GET"])
def latest():
    """The dashboard polls this a couple of times a second for live data."""
    with _lock:
        data = dict(state)
        data["pps_history"] = list(pps_history)
    return jsonify(data)


@app.route("/")
def index():
    return render_template("index.html")


if __name__ == "__main__":
    # host=0.0.0.0 so the ESP32 on your LAN can reach it.
    # debug=True gives auto-reload while you edit in PyCharm.
    app.run(host="0.0.0.0", port=5000, debug=True)
