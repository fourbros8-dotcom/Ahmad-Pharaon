"""
============================================================================
 ESP32 Packet-Sniffer Dashboard  --  ZERO-INSTALL standalone version
============================================================================
 This file uses ONLY the Python standard library. There is nothing to
 pip-install. Just:

   1. Open PyCharm  ->  New Project (or any project).
   2. Create a new Python file and paste this whole file in.
   3. Press Run (Shift + F10).
   4. Open  http://localhost:5000  in your browser.

 Point your ESP32 sketch's serverURL at this machine, e.g.
   http://<your-PC-LAN-IP>:5000/api/network-data

 Requires Python 3.7+ (that ships with PyCharm's interpreter setup).

 NOTE: Wi-Fi passwords are never shown -- WPA/WPA2/WPA3 passphrases are not
 transmitted over the air and cannot be captured by a sniffer. The
 "connected network" column is derived from beacon frames, which is legit.
============================================================================
"""

import json
from collections import deque
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from threading import Lock

HOST = "0.0.0.0"   # listen on all interfaces so the ESP32 can reach it
# NOTE: On macOS, port 5000 (and 7000) are used by the AirPlay Receiver
# service, so binding to 5000 fails with "Address already in use". We default
# to 8000, which is normally free. If 8000 is also busy, change this number
# (e.g. 8080 or 5050) -- and use the same port in the ESP32 sketch's serverURL.
PORT = 8000

# ---------------------------------------------------------------------------
# In-memory state (no database needed for a single ESP32 feeding one page).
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
pps_history = deque(maxlen=60)


# ---------------------------------------------------------------------------
# The dashboard page (served inline so this stays a single file).
# ---------------------------------------------------------------------------
PAGE = r"""<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0">
  <title>ESP32 Packet Sniffer Dashboard</title>
  <style>
    :root {
      --bg: #0d1117; --panel: #161b22; --panel2: #1c2230;
      --border: #2a3140; --text: #e6edf3; --muted: #8b949e;
      --accent: #2f81f7; --green: #3fb950; --amber: #d29922;
      --red: #f85149; --purple: #a371f7;
    }
    * { box-sizing: border-box; }
    body {
      margin: 0; background: var(--bg); color: var(--text);
      font-family: "Segoe UI", Roboto, Helvetica, Arial, sans-serif; font-size: 14px;
    }
    header {
      padding: 16px 22px; border-bottom: 1px solid var(--border);
      display: flex; align-items: center; justify-content: space-between;
      flex-wrap: wrap; gap: 10px; background: var(--panel);
    }
    header h1 { font-size: 18px; margin: 0; letter-spacing: .3px; }
    .status { font-size: 12px; color: var(--muted); }
    .dot { display:inline-block; width:9px; height:9px; border-radius:50%;
           background: var(--red); margin-right:6px; vertical-align:middle; }
    .dot.live { background: var(--green); box-shadow: 0 0 8px var(--green); }
    main { padding: 22px; max-width: 1400px; margin: 0 auto; }
    .stats { display: grid; grid-template-columns: repeat(auto-fit, minmax(170px,1fr));
             gap: 14px; margin-bottom: 22px; }
    .stat { background: var(--panel); border: 1px solid var(--border);
            border-radius: 10px; padding: 16px 18px; }
    .stat .label { color: var(--muted); font-size: 12px; text-transform: uppercase; letter-spacing: .5px; }
    .stat .value { font-size: 30px; font-weight: 700; margin-top: 6px; }
    .stat .value.accent { color: var(--accent); }
    .stat .value.green { color: var(--green); }
    .stat .sub { color: var(--muted); font-size: 12px; margin-top: 2px; }
    .rate-wrap { background: var(--panel); border: 1px solid var(--border);
                 border-radius: 10px; padding: 16px 18px; margin-bottom: 22px; }
    .rate-wrap .label { color: var(--muted); font-size: 12px; text-transform: uppercase;
                        letter-spacing:.5px; margin-bottom: 10px; }
    canvas { width: 100%; height: 90px; display: block; }
    section { margin-bottom: 26px; }
    section h2 { font-size: 15px; margin: 0 0 10px; display:flex; align-items:center; gap:8px; }
    .badge { background: var(--panel2); border:1px solid var(--border); color: var(--muted);
             border-radius: 20px; padding: 2px 10px; font-size: 12px; font-weight: 500; }
    .table-wrap { overflow-x: auto; border: 1px solid var(--border); border-radius: 10px; }
    table { width: 100%; border-collapse: collapse; font-size: 13px; min-width: 640px; }
    thead th { background: var(--panel2); text-align: left; padding: 10px 12px; color: var(--muted);
               font-weight: 600; position: sticky; top: 0; border-bottom: 1px solid var(--border); white-space: nowrap; }
    tbody td { padding: 9px 12px; border-bottom: 1px solid var(--border); }
    tbody tr:last-child td { border-bottom: none; }
    tbody tr:hover { background: rgba(47,129,247,0.06); }
    .mono { font-family: "SF Mono", Consolas, monospace; font-size: 12px; }
    .ssid { color: var(--green); font-weight: 600; }
    .ssid.none { color: var(--muted); font-weight: 400; font-style: italic; }
    .pill { padding: 1px 8px; border-radius: 12px; font-size: 11px; font-weight: 600; }
    .pill.mgmt { background: rgba(163,113,247,.15); color: var(--purple); }
    .pill.data { background: rgba(63,185,80,.15); color: var(--green); }
    .pill.ctrl { background: rgba(210,153,34,.15); color: var(--amber); }
    .rssi-strong { color: var(--green); } .rssi-mid { color: var(--amber); } .rssi-weak { color: var(--red); }
    .hex { font-family: "SF Mono", Consolas, monospace; font-size: 11px; color: var(--muted); }
    .empty { padding: 24px; text-align: center; color: var(--muted); }
    .note { background: var(--panel); border:1px solid var(--border); border-left: 3px solid var(--amber);
            border-radius: 8px; padding: 12px 16px; color: var(--muted); font-size: 12.5px; margin-bottom: 22px; }
  </style>
</head>
<body>
  <header>
    <h1>&#128225; ESP32 Packet Sniffer</h1>
    <div class="status">
      <span id="dot" class="dot"></span>
      <span id="statusText">waiting for data&hellip;</span>
      &nbsp;|&nbsp; ch <b id="channel">&ndash;</b>
      &nbsp;|&nbsp; last update <span id="lastUpdate">never</span>
    </div>
  </header>
  <main>
    <div class="stats">
      <div class="stat"><div class="label">Packets / second</div>
        <div class="value green" id="pps">0</div><div class="sub">live capture rate</div></div>
      <div class="stat"><div class="label">Total packets</div>
        <div class="value accent" id="totalPackets">0</div><div class="sub">since sniffer boot</div></div>
      <div class="stat"><div class="label">Devices seen</div>
        <div class="value" id="deviceCount">0</div><div class="sub">stations transmitting</div></div>
      <div class="stat"><div class="label">Access points</div>
        <div class="value" id="apCount">0</div><div class="sub">networks in range</div></div>
    </div>
    <div class="rate-wrap">
      <div class="label">Packet rate (last 60 samples)</div>
      <canvas id="sparkline"></canvas>
    </div>
    <div class="note">
      Wi-Fi passwords are intentionally not shown: WPA/WPA2/WPA3 passphrases are never
      transmitted over the air, so they cannot be captured by a sniffer. The
      "connected network" column below is derived legitimately by matching each device's
      BSSID against nearby beacon frames.
    </div>
    <section>
      <h2>Devices <span class="badge" id="devBadge">0</span></h2>
      <div class="table-wrap"><table>
        <thead><tr>
          <th>MAC address</th><th>Vendor</th><th>Connected network (SSID)</th>
          <th>BSSID</th><th>Ch</th><th>RSSI</th><th>Packets</th><th>mgmt / data / ctrl</th>
        </tr></thead>
        <tbody id="devicesBody"><tr><td colspan="8" class="empty">No devices captured yet.</td></tr></tbody>
      </table></div>
    </section>
    <section>
      <h2>Access points <span class="badge" id="apBadge">0</span></h2>
      <div class="table-wrap"><table>
        <thead><tr><th>SSID</th><th>BSSID</th><th>Ch</th><th>RSSI</th><th>Packets</th></tr></thead>
        <tbody id="apsBody"><tr><td colspan="5" class="empty">No access points heard yet.</td></tr></tbody>
      </table></div>
    </section>
    <section>
      <h2>Recent packets <span class="badge">content preview</span></h2>
      <div class="table-wrap"><table>
        <thead><tr><th>Type</th><th>Subtype</th><th>Source</th><th>Destination</th>
          <th>BSSID</th><th>Len</th><th>RSSI</th><th>Payload (hex)</th></tr></thead>
        <tbody id="recentBody"><tr><td colspan="8" class="empty">No packets captured yet.</td></tr></tbody>
      </table></div>
    </section>
  </main>
  <script>
    const POLL_MS = 1500;
    function rssiClass(r){ if(r>=-60)return"rssi-strong"; if(r>=-75)return"rssi-mid"; return"rssi-weak"; }
    function esc(s){ return String(s==null?"":s).replace(/&/g,"&amp;").replace(/</g,"&lt;").replace(/>/g,"&gt;"); }
    function setLive(live,text){
      document.getElementById("dot").className="dot"+(live?" live":"");
      document.getElementById("statusText").textContent=text;
    }
    async function poll(){
      try{ const res=await fetch("/api/latest",{cache:"no-store"}); render(await res.json()); }
      catch(e){ setLive(false,"server unreachable"); }
    }
    function render(d){
      const fresh = d.last_update && d.last_update!==null;
      setLive(fresh, fresh?"receiving data":"waiting for data…");
      document.getElementById("pps").textContent = (d.packets_per_second ?? 0);
      document.getElementById("totalPackets").textContent = (d.total_packets ?? 0).toLocaleString();
      document.getElementById("deviceCount").textContent = d.device_count ?? 0;
      document.getElementById("apCount").textContent = d.ap_count ?? 0;
      document.getElementById("channel").textContent = d.current_channel ?? "–";
      document.getElementById("lastUpdate").textContent = d.last_update ?? "never";
      document.getElementById("devBadge").textContent = (d.devices||[]).length;
      document.getElementById("apBadge").textContent = (d.access_points||[]).length;

      const db=document.getElementById("devicesBody");
      const devs=(d.devices||[]).slice().sort((a,b)=>(b.totalPackets||0)-(a.totalPackets||0));
      db.innerHTML = devs.length===0
        ? '<tr><td colspan="8" class="empty">No devices captured yet.</td></tr>'
        : devs.map(v=>{
            const ssid = v.connected_ssid && v.connected_ssid.length
              ? '<span class="ssid">'+esc(v.connected_ssid)+'</span>'
              : '<span class="ssid none">unknown</span>';
            return '<tr>'+
              '<td class="mono">'+esc(v.mac)+'</td>'+
              '<td>'+esc(v.vendor)+'</td>'+
              '<td>'+ssid+'</td>'+
              '<td class="mono">'+esc(v.bssid||"–")+'</td>'+
              '<td>'+esc(v.channel)+'</td>'+
              '<td class="'+rssiClass(v.rssi)+'">'+esc(v.rssi)+' dBm</td>'+
              '<td><b>'+esc(v.totalPackets)+'</b></td>'+
              '<td class="mono">'+esc(v.mgmt)+' / '+esc(v.data)+' / '+esc(v.ctrl)+'</td>'+
            '</tr>';
          }).join("");

      const ab=document.getElementById("apsBody");
      const aps=(d.access_points||[]).slice().sort((a,b)=>(b.packets||0)-(a.packets||0));
      ab.innerHTML = aps.length===0
        ? '<tr><td colspan="5" class="empty">No access points heard yet.</td></tr>'
        : aps.map(a=>'<tr>'+
            '<td><span class="ssid '+(a.ssid?'':'none')+'">'+esc(a.ssid||"<hidden>")+'</span></td>'+
            '<td class="mono">'+esc(a.bssid)+'</td>'+
            '<td>'+esc(a.channel)+'</td>'+
            '<td class="'+rssiClass(a.rssi)+'">'+esc(a.rssi)+' dBm</td>'+
            '<td>'+esc(a.packets)+'</td>'+
          '</tr>').join("");

      const rb=document.getElementById("recentBody");
      const recent=d.recent_packets||[];
      rb.innerHTML = recent.length===0
        ? '<tr><td colspan="8" class="empty">No packets captured yet.</td></tr>'
        : recent.map(p=>'<tr>'+
            '<td><span class="pill '+esc(p.type)+'">'+esc(p.type)+'</span></td>'+
            '<td>'+esc(p.subtype)+'</td>'+
            '<td class="mono">'+esc(p.src)+'</td>'+
            '<td class="mono">'+esc(p.dst)+'</td>'+
            '<td class="mono">'+esc(p.bssid)+'</td>'+
            '<td>'+esc(p.length)+'</td>'+
            '<td class="'+rssiClass(p.rssi)+'">'+esc(p.rssi)+'</td>'+
            '<td class="hex">'+esc(p.hex)+'</td>'+
          '</tr>').join("");

      drawSparkline(d.pps_history||[]);
    }
    function drawSparkline(history){
      const canvas=document.getElementById("sparkline");
      const dpr=window.devicePixelRatio||1, w=canvas.clientWidth, h=canvas.clientHeight;
      canvas.width=w*dpr; canvas.height=h*dpr;
      const ctx=canvas.getContext("2d"); ctx.scale(dpr,dpr); ctx.clearRect(0,0,w,h);
      if(history.length<2) return;
      const vals=history.map(p=>p.pps), max=Math.max(1,...vals), stepX=w/(history.length-1);
      ctx.beginPath(); ctx.moveTo(0,h);
      history.forEach((p,i)=>{ const x=i*stepX, y=h-(p.pps/max)*(h-8)-4; ctx.lineTo(x,y); });
      ctx.lineTo(w,h); ctx.closePath(); ctx.fillStyle="rgba(63,185,80,0.12)"; ctx.fill();
      ctx.beginPath();
      history.forEach((p,i)=>{ const x=i*stepX, y=h-(p.pps/max)*(h-8)-4; i===0?ctx.moveTo(x,y):ctx.lineTo(x,y); });
      ctx.strokeStyle="#3fb950"; ctx.lineWidth=2; ctx.stroke();
      ctx.fillStyle="#8b949e"; ctx.font="11px monospace"; ctx.fillText("peak "+max+" pkt/s",4,12);
    }
    poll(); setInterval(poll, POLL_MS);
  </script>
</body>
</html>
"""


# ---------------------------------------------------------------------------
# HTTP request handler (stdlib http.server -- no external packages).
# ---------------------------------------------------------------------------
class Handler(BaseHTTPRequestHandler):

    def _send(self, code, body, content_type):
        data = body.encode("utf-8") if isinstance(body, str) else body
        self.send_response(code)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path == "/" or self.path.startswith("/index"):
            self._send(200, PAGE, "text/html; charset=utf-8")
        elif self.path.startswith("/api/latest"):
            with _lock:
                data = dict(state)
                data["pps_history"] = list(pps_history)
            self._send(200, json.dumps(data), "application/json")
        else:
            self._send(404, json.dumps({"error": "not found"}), "application/json")

    def do_POST(self):
        if not self.path.startswith("/api/network-data"):
            self._send(404, json.dumps({"error": "not found"}), "application/json")
            return

        length = int(self.headers.get("Content-Length", 0) or 0)
        raw = self.rfile.read(length) if length else b""
        try:
            payload = json.loads(raw.decode("utf-8"))
        except (ValueError, UnicodeDecodeError):
            self._send(400, json.dumps({"status": "error",
                                        "message": "invalid or empty JSON"}),
                       "application/json")
            return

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
            state["last_source_ip"]     = self.client_address[0]
            pps_history.append({
                "t": now.strftime("%H:%M:%S"),
                "pps": round(float(state["packets_per_second"]), 1),
                "total": state["total_packets"],
            })

        print("[%s] snapshot from %s: %d devices, %d APs, %s total pkts, %s pkt/s"
              % (now.strftime("%H:%M:%S"), self.client_address[0],
                 state["device_count"], state["ap_count"],
                 state["total_packets"], state["packets_per_second"]))

        self._send(200, json.dumps({"status": "ok"}), "application/json")

    # Quieter console: drop the default per-request log line.
    def log_message(self, fmt, *args):
        return


def main():
    try:
        server = ThreadingHTTPServer((HOST, PORT), Handler)
    except OSError as e:
        # errno 48 (macOS) / 98 (Linux) / 10048 (Windows) = port already in use
        print("!" * 60)
        print(" Could not start: port %d is already in use." % PORT)
        print(" On macOS, the AirPlay Receiver service uses ports 5000 & 7000.")
        print(" Fix: near the top of this file change  PORT = %d  to another" % PORT)
        print("      number such as 8080 or 5050, then Run again.")
        print(" (Also stop any earlier copy of this script still running --")
        print("  look for a red square Stop button in PyCharm.)")
        print(" Details:", e)
        print("!" * 60)
        return

    print("=" * 60)
    print(" ESP32 Packet Sniffer dashboard (zero-install / stdlib only)")
    print(" Open in your browser:   http://localhost:%d" % PORT)
    print(" ESP32 should POST to:    http://<this-PC-LAN-IP>:%d/api/network-data" % PORT)
    print(" Press Ctrl+C (or Stop in PyCharm) to quit.")
    print("=" * 60)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nShutting down.")
        server.shutdown()


if __name__ == "__main__":
    main()
