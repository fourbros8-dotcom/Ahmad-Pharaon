/*
 * ============================================================================
 *  ESP32 UNIVERSAL Wi-Fi PACKET SNIFFER  (simple SSID + password version)
 * ============================================================================
 *  Runs the ESP32 radio in PROMISCUOUS (monitor) mode, hops channels, and
 *  sees 802.11 frames from EVERY nearby network. It tracks every device that
 *  transmits, correlates each device to the SSID it is associated with,
 *  counts packets and the live packet rate, extracts the readable parts of
 *  packet content, then periodically uploads everything as JSON to the
 *  Python dashboard.
 *
 *  DOES IT NEED THE INTERNET?  No. It only needs to be on the SAME local
 *  Wi-Fi network as the PC running the dashboard. Any of these work and none
 *  of them need an internet connection:
 *     - your home Wi-Fi router (internet can be unplugged),
 *     - a phone hotspot, or
 *     - a hotspot your PC/Mac shares.
 *  It just has to be a network your PC is also on, so the ESP32 can reach it.
 *
 *  ABOUT PASSWORDS: this firmware does NOT and CANNOT recover other networks'
 *  Wi-Fi passwords. WPA/WPA2/WPA3 passphrases are never sent over the air, so
 *  a sniffer has nothing to read. It only shows which SSID a device is on, by
 *  matching its BSSID against nearby beacon frames.
 *
 *  Only run this on networks/devices you own or are authorized to monitor.
 * ============================================================================
 */

#include <WiFi.h>
#include <HTTPClient.h>
#include "esp_wifi.h"

// ---------------------------------------------------------------------------
// 1. CONFIG  -- edit these three lines only
// ---------------------------------------------------------------------------
const char* ssid     = "YOUR_WIFI_NAME";       // the Wi-Fi the ESP32 uploads through
const char* password = "YOUR_WIFI_PASSWORD";   // that Wi-Fi's password

// The address of the PC running the Python dashboard. Use that PC's LAN IP
// (NOT "localhost") and the port the dashboard prints (default 8000).
// Find the IP:  macOS/Linux -> `ifconfig` / `ip addr`,  Windows -> `ipconfig`.
const char* serverURL = "http://192.168.1.50:8000/api/network-data";

// ---------------------------------------------------------------------------
// 2. TUNABLES
// ---------------------------------------------------------------------------
#define CHANNEL_HOP_INTERVAL 250     // ms between channel hops while sniffing
#define SEND_INTERVAL        15000   // ms between uploads to the server
#define MAX_DEVICES          80      // max client stations tracked
#define MAX_APS              40      // max access points tracked
#define MAX_RECENT           12      // ring buffer of most-recent packets
#define HEX_PREVIEW_BYTES     16     // bytes of payload shown as hex preview
#define MAX_CHANNEL          13      // highest 2.4GHz channel to hop to

// ---------------------------------------------------------------------------
// 3. DATA STRUCTURES
// ---------------------------------------------------------------------------
struct SnifferDevice {
  String  mac;
  String  bssid;        // the AP this station is talking to (if known)
  int     totalPackets;
  int     rssi;
  int     channel;
  int     mgmtPkts;
  int     dataPkts;
  int     ctrlPkts;
  String  vendor;
  unsigned long firstSeen;
  unsigned long lastSeen;
};

struct AccessPoint {
  String  bssid;
  String  ssid;
  int     channel;
  int     rssi;
  int     packets;
  unsigned long lastSeen;
};

struct RecentPacket {
  String   type;        // "mgmt" / "data" / "ctrl"
  String   subtype;
  String   src;
  String   dst;
  String   bssid;
  int      channel;
  int      rssi;
  int      length;
  String   hexPreview;
};

SnifferDevice devices[MAX_DEVICES];
AccessPoint   aps[MAX_APS];
RecentPacket  recent[MAX_RECENT];

int deviceCount = 0;
int apCount     = 0;
int recentHead  = 0;
int recentCount = 0;

volatile unsigned long totalPackets = 0;
unsigned long packetsAtLastWindow   = 0;
float packetsPerSecond              = 0.0;

int currentChannel = 1;
unsigned long lastChannelHop = 0;
unsigned long lastSendTime   = 0;
unsigned long lastRateCalc   = 0;

// ---------------------------------------------------------------------------
// 4. SETUP
// ---------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(500);

  Serial.println("\n=== ESP32 UNIVERSAL PACKET SNIFFER ===");
  Serial.println("Mode: promiscuous / monitor (all nearby networks)");
  Serial.print("Uploading to: ");
  Serial.println(serverURL);

  // Bring the Wi-Fi stack up in STA mode (this calls esp_wifi_init() for us --
  // do NOT call esp_wifi_init() again).
  WiFi.mode(WIFI_MODE_STA);
  WiFi.disconnect();
  delay(200);

  startSniffer();
  Serial.println("Promiscuous mode started. Listening...\n");
}

// ---------------------------------------------------------------------------
// 5. MAIN LOOP
// ---------------------------------------------------------------------------
void loop() {
  unsigned long now = millis();

  if (now - lastChannelHop > CHANNEL_HOP_INTERVAL) {
    hopChannel();
    lastChannelHop = now;
  }

  if (now - lastRateCalc >= 1000) {
    unsigned long delta = totalPackets - packetsAtLastWindow;
    packetsPerSecond    = delta * 1000.0 / (now - lastRateCalc);
    packetsAtLastWindow = totalPackets;
    lastRateCalc        = now;
  }

  if (now - lastSendTime > SEND_INTERVAL) {
    sendData();
    lastSendTime = millis();
  }
}

// ---------------------------------------------------------------------------
// 6. SNIFFER CONTROL
// ---------------------------------------------------------------------------
void startSniffer() {
  esp_wifi_set_promiscuous(false);
  esp_wifi_set_promiscuous_rx_cb(&snifferCallback);
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(currentChannel, WIFI_SECOND_CHAN_NONE);
}

void stopSniffer() {
  esp_wifi_set_promiscuous(false);
}

void hopChannel() {
  currentChannel = (currentChannel % MAX_CHANNEL) + 1;
  esp_wifi_set_channel(currentChannel, WIFI_SECOND_CHAN_NONE);
}

// ---------------------------------------------------------------------------
// 7. PROMISCUOUS CALLBACK  -- runs for every captured frame
// ---------------------------------------------------------------------------
void snifferCallback(void* buf, wifi_promiscuous_pkt_type_t type) {
  const wifi_promiscuous_pkt_t* pkt = (wifi_promiscuous_pkt_t*)buf;
  const uint8_t* frame = pkt->payload;
  const int len = pkt->rx_ctrl.sig_len;
  if (len < 10) return;

  totalPackets++;

  const uint8_t fcByte0 = frame[0];
  const uint8_t fcByte1 = frame[1];
  const uint8_t frameType    = (fcByte0 & 0x0C) >> 2;   // 0=mgmt 1=ctrl 2=data
  const uint8_t frameSubtype = (fcByte0 & 0xF0) >> 4;
  const bool toDS   = fcByte1 & 0x01;
  const bool fromDS = fcByte1 & 0x02;

  const uint8_t* addr1 = frame + 4;
  const uint8_t* addr2 = (len >= 16) ? frame + 10 : nullptr;
  const uint8_t* addr3 = (len >= 22) ? frame + 16 : nullptr;

  char macBuf[18];

  if (frameType == 0x00) {
    // MANAGEMENT frame
    if (addr2) {
      updateDevice(addr2, pkt->rx_ctrl.rssi, currentChannel, 'm');
      if ((frameSubtype == 0x08 || frameSubtype == 0x05) && len > 38) {
        String foundSsid = parseSsid(frame, len, /*fixedFieldLen=*/12);
        macToStr(addr2, macBuf);
        updateAp(macBuf, foundSsid, currentChannel, pkt->rx_ctrl.rssi);
      }
    }
    addRecent("mgmt", mgmtSubtypeName(frameSubtype), addr2, addr1, addr3,
              pkt->rx_ctrl.rssi, len, frame);
  }
  else if (frameType == 0x02) {
    // DATA frame -- use ToDS/FromDS to identify the station vs the BSSID
    const uint8_t* staAddr   = nullptr;
    const uint8_t* bssidAddr = nullptr;
    if (!toDS && !fromDS)      { staAddr = addr2; bssidAddr = addr3; }
    else if (!toDS && fromDS)  { staAddr = addr1; bssidAddr = addr2; }
    else if (toDS && !fromDS)  { staAddr = addr2; bssidAddr = addr1; }
    else                       { staAddr = addr2; bssidAddr = addr1; }

    if (staAddr) {
      SnifferDevice* d = updateDevice(staAddr, pkt->rx_ctrl.rssi, currentChannel, 'd');
      if (d && bssidAddr) {
        macToStr(bssidAddr, macBuf);
        d->bssid = macBuf;
      }
    }
    addRecent("data", dataSubtypeName(frameSubtype), addr2, addr1, addr3,
              pkt->rx_ctrl.rssi, len, frame);
  }
  else {
    // CONTROL frame
    if (addr2 && len >= 16) {
      updateDevice(addr2, pkt->rx_ctrl.rssi, currentChannel, 'c');
    }
    addRecent("ctrl", ctrlSubtypeName(frameSubtype), addr2, addr1, nullptr,
              pkt->rx_ctrl.rssi, len, frame);
  }
}

// ---------------------------------------------------------------------------
// 8. DEVICE / AP TABLE HELPERS
// ---------------------------------------------------------------------------
SnifferDevice* updateDevice(const uint8_t* mac, int rssi, int channel, char kind) {
  if (mac[0] & 0x01) return nullptr;   // skip broadcast/multicast

  char macStr[18];
  macToStr(mac, macStr);

  SnifferDevice* dev = nullptr;
  for (int i = 0; i < deviceCount; i++) {
    if (devices[i].mac == macStr) { dev = &devices[i]; break; }
  }
  if (!dev) {
    if (deviceCount >= MAX_DEVICES) return nullptr;
    dev = &devices[deviceCount++];
    dev->mac          = macStr;
    dev->bssid        = "";
    dev->totalPackets = 0;
    dev->mgmtPkts     = 0;
    dev->dataPkts     = 0;
    dev->ctrlPkts     = 0;
    dev->vendor       = getVendorFromMAC(macStr);
    dev->firstSeen    = millis();
    dev->rssi         = rssi;
    dev->channel      = channel;
  }

  dev->totalPackets++;
  dev->rssi     = (dev->rssi * 3 + rssi) / 4;
  dev->lastSeen = millis();
  dev->channel  = channel;
  if      (kind == 'm') dev->mgmtPkts++;
  else if (kind == 'd') dev->dataPkts++;
  else                  dev->ctrlPkts++;
  return dev;
}

void updateAp(const char* bssid, const String& ssid, int channel, int rssi) {
  AccessPoint* ap = nullptr;
  for (int i = 0; i < apCount; i++) {
    if (aps[i].bssid == bssid) { ap = &aps[i]; break; }
  }
  if (!ap) {
    if (apCount >= MAX_APS) return;
    ap = &aps[apCount++];
    ap->bssid   = bssid;
    ap->packets = 0;
  }
  if (ssid.length() > 0) ap->ssid = ssid;
  ap->channel  = channel;
  ap->rssi     = rssi;
  ap->packets++;
  ap->lastSeen = millis();
}

String ssidForBssid(const String& bssid) {
  if (bssid.length() == 0) return "";
  for (int i = 0; i < apCount; i++) {
    if (aps[i].bssid == bssid) return aps[i].ssid;
  }
  return "";
}

// ---------------------------------------------------------------------------
// 9. FRAME PARSING HELPERS
// ---------------------------------------------------------------------------
String parseSsid(const uint8_t* frame, int len, int fixedFieldLen) {
  int pos = 24 + fixedFieldLen;
  while (pos + 2 <= len) {
    uint8_t tagId  = frame[pos];
    uint8_t tagLen = frame[pos + 1];
    if (pos + 2 + tagLen > len) break;
    if (tagId == 0) {
      if (tagLen == 0) return "<hidden>";
      String s;
      for (int i = 0; i < tagLen; i++) {
        char c = (char)frame[pos + 2 + i];
        s += (c >= 32 && c < 127) ? c : '.';
      }
      return s;
    }
    pos += 2 + tagLen;
  }
  return "";
}

void macToStr(const uint8_t* mac, char* out) {
  snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void addRecent(const char* type, const String& subtype,
               const uint8_t* src, const uint8_t* dst, const uint8_t* bssid,
               int rssi, int len, const uint8_t* frame) {
  RecentPacket& r = recent[recentHead];
  char b[18];
  r.type    = type;
  r.subtype = subtype;
  if (src)   { macToStr(src, b);   r.src   = b; } else r.src   = "-";
  if (dst)   { macToStr(dst, b);   r.dst   = b; } else r.dst   = "-";
  if (bssid) { macToStr(bssid, b); r.bssid = b; } else r.bssid = "-";
  r.channel = currentChannel;
  r.rssi    = rssi;
  r.length  = len;

  int start = 24;
  if (start >= len) start = 0;
  int n = len - start;
  if (n > HEX_PREVIEW_BYTES) n = HEX_PREVIEW_BYTES;
  String hx;
  for (int i = 0; i < n; i++) {
    char hb[4];
    snprintf(hb, sizeof(hb), "%02X ", frame[start + i]);
    hx += hb;
  }
  r.hexPreview = hx;

  recentHead = (recentHead + 1) % MAX_RECENT;
  if (recentCount < MAX_RECENT) recentCount++;
}

String mgmtSubtypeName(uint8_t s) {
  switch (s) {
    case 0x00: return "assoc-req";
    case 0x01: return "assoc-resp";
    case 0x02: return "reassoc-req";
    case 0x03: return "reassoc-resp";
    case 0x04: return "probe-req";
    case 0x05: return "probe-resp";
    case 0x08: return "beacon";
    case 0x0A: return "disassoc";
    case 0x0B: return "auth";
    case 0x0C: return "deauth";
    default:   return "mgmt-" + String(s);
  }
}
String dataSubtypeName(uint8_t s) {
  switch (s) {
    case 0x00: return "data";
    case 0x04: return "null";
    case 0x08: return "qos-data";
    case 0x0C: return "qos-null";
    default:   return "data-" + String(s);
  }
}
String ctrlSubtypeName(uint8_t s) {
  switch (s) {
    case 0x0B: return "rts";
    case 0x0C: return "cts";
    case 0x0D: return "ack";
    case 0x08: return "block-ack-req";
    case 0x09: return "block-ack";
    default:   return "ctrl-" + String(s);
  }
}

// ---------------------------------------------------------------------------
// 10. VENDOR LOOKUP (small offline OUI table)
// ---------------------------------------------------------------------------
String getVendorFromMAC(String mac) {
  String prefix = mac.substring(0, 8);
  prefix.toUpperCase();
  if (prefix.startsWith("A4:CB:15")) return "TP-Link";
  if (prefix.startsWith("DC:A6:32")) return "Raspberry Pi";
  if (prefix.startsWith("8C:85:90")) return "Apple";
  if (prefix.startsWith("18:68:CB")) return "Huawei";
  if (prefix.startsWith("34:E2:FD")) return "Google";
  if (prefix.startsWith("00:1A:2B")) return "Samsung";
  if (prefix.startsWith("14:CC:20")) return "Sony";
  if (prefix.startsWith("30:AE:A4")) return "Microsoft";
  if (prefix.startsWith("5C:EA:1D")) return "Xiaomi";
  if (prefix.startsWith("B8:27:EB")) return "Raspberry Pi";
  if (prefix.startsWith("C0:56:27")) return "Belkin";
  if (prefix.startsWith("D8:31:CF")) return "Samsung";
  if (prefix.startsWith("E4:CE:70")) return "Netgear";
  if (prefix.startsWith("F4:5C:89")) return "Apple";
  if (prefix.startsWith("FC:15:B4")) return "Huawei";
  return "Unknown";
}

// ---------------------------------------------------------------------------
// 11. BUILD JSON + UPLOAD
// ---------------------------------------------------------------------------
String jsonEscape(const String& in) {
  String out;
  for (unsigned int i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c == '"' || c == '\\') { out += '\\'; out += c; }
    else if (c == '\n') out += "\\n";
    else out += c;
  }
  return out;
}

String createJSON() {
  String json = "{";
  json += "\"total_packets\":" + String(totalPackets) + ",";
  json += "\"packets_per_second\":" + String(packetsPerSecond, 1) + ",";
  json += "\"current_channel\":" + String(currentChannel) + ",";
  json += "\"device_count\":" + String(deviceCount) + ",";
  json += "\"ap_count\":" + String(apCount) + ",";

  json += "\"devices\":[";
  for (int i = 0; i < deviceCount; i++) {
    if (i > 0) json += ",";
    String ssid = ssidForBssid(devices[i].bssid);
    json += "{";
    json += "\"mac\":\"" + devices[i].mac + "\",";
    json += "\"vendor\":\"" + jsonEscape(devices[i].vendor) + "\",";
    json += "\"connected_ssid\":\"" + jsonEscape(ssid) + "\",";
    json += "\"bssid\":\"" + devices[i].bssid + "\",";
    json += "\"totalPackets\":" + String(devices[i].totalPackets) + ",";
    json += "\"mgmt\":" + String(devices[i].mgmtPkts) + ",";
    json += "\"data\":" + String(devices[i].dataPkts) + ",";
    json += "\"ctrl\":" + String(devices[i].ctrlPkts) + ",";
    json += "\"rssi\":" + String(devices[i].rssi) + ",";
    json += "\"channel\":" + String(devices[i].channel);
    json += "}";
  }
  json += "],";

  json += "\"access_points\":[";
  for (int i = 0; i < apCount; i++) {
    if (i > 0) json += ",";
    json += "{";
    json += "\"bssid\":\"" + aps[i].bssid + "\",";
    json += "\"ssid\":\"" + jsonEscape(aps[i].ssid) + "\",";
    json += "\"channel\":" + String(aps[i].channel) + ",";
    json += "\"rssi\":" + String(aps[i].rssi) + ",";
    json += "\"packets\":" + String(aps[i].packets);
    json += "}";
  }
  json += "],";

  json += "\"recent_packets\":[";
  int emitted = 0;
  for (int k = 0; k < recentCount; k++) {
    int idx = (recentHead - 1 - k + MAX_RECENT * 2) % MAX_RECENT;
    RecentPacket& r = recent[idx];
    if (emitted > 0) json += ",";
    json += "{";
    json += "\"type\":\"" + r.type + "\",";
    json += "\"subtype\":\"" + jsonEscape(r.subtype) + "\",";
    json += "\"src\":\"" + r.src + "\",";
    json += "\"dst\":\"" + r.dst + "\",";
    json += "\"bssid\":\"" + r.bssid + "\",";
    json += "\"channel\":" + String(r.channel) + ",";
    json += "\"rssi\":" + String(r.rssi) + ",";
    json += "\"length\":" + String(r.length) + ",";
    json += "\"hex\":\"" + jsonEscape(r.hexPreview) + "\"";
    json += "}";
    emitted++;
  }
  json += "]";

  json += "}";
  return json;
}

void sendData() {
  String jsonData = createJSON();
  Serial.printf("Uploading (%u devices, %u APs, %.1f pkt/s, %s bytes)...\n",
                deviceCount, apCount, packetsPerSecond,
                String(jsonData.length()).c_str());

  // Pause sniffing so the radio is free to associate and transmit.
  stopSniffer();

  // Connect to the upload network (simple WPA2 SSID + password).
  WiFi.mode(WIFI_MODE_STA);
  WiFi.begin(ssid, password);

  int retries = 0;
  while (WiFi.status() != WL_CONNECTED && retries < 30) {
    delay(300);
    Serial.print(".");
    retries++;
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("Connected: " + WiFi.localIP().toString());
    HTTPClient http;
    http.begin(serverURL);
    http.addHeader("Content-Type", "application/json");
    int code = http.POST(jsonData);
    if (code > 0) Serial.println("Upload OK, HTTP " + String(code));
    else          Serial.println("Upload failed: " + http.errorToString(code));
    http.end();
  } else {
    Serial.println("Could not connect to upload network; will retry next cycle.");
    Serial.println("  -> check the ssid/password, and that the PC is on the same Wi-Fi.");
  }

  // Disconnect and resume sniffing.
  WiFi.disconnect(true);
  delay(100);
  startSniffer();
}
