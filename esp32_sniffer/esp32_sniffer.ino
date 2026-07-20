/*
 * ============================================================================
 *  ESP32 UNIVERSAL Wi-Fi PACKET SNIFFER
 * ============================================================================
 *  What it does
 *  ------------
 *   - Runs the ESP32 radio in PROMISCUOUS (monitor) mode and hops channels,
 *     so it sees 802.11 frames from EVERY nearby network, not just one.
 *   - Tracks every device (station) that transmits, plus every access point,
 *     counting packets per device and per second.
 *   - Correlates each client device to the SSID of the network it is
 *     associated with, by matching the BSSID it talks to against the SSIDs
 *     seen in beacon / probe-response frames.
 *   - Extracts the readable parts of packet content (frame type/subtype,
 *     SSID tags, a short hex preview) and keeps the last few packets.
 *   - Periodically stops sniffing, connects to Wi-Fi, POSTs everything as
 *     JSON to your Python server, then resumes sniffing.
 *
 *  What it CANNOT do (and why)
 *  ---------------------------
 *   - It cannot recover the Wi-Fi PASSWORD of a network. WPA/WPA2/WPA3
 *     passphrases are never transmitted over the air. A joining device
 *     proves it knows the passphrase through a cryptographic 4-way
 *     handshake (derived keys), so there is nothing in the captured traffic
 *     to read the password from. Passwords can only be recovered by an
 *     offline cracking attack against a captured handshake, which is only
 *     legitimate on a network you own or are authorized to test. This
 *     firmware does not do that.
 *   - On WPA2/WPA3 networks the DATA payload is encrypted, so the "content
 *     preview" only shows readable bytes for open networks and unencrypted
 *     management frames; encrypted payloads show as ciphertext.
 *
 *  Legal note: only run this on networks and devices you own or have
 *  explicit permission to monitor. Passive monitoring of third-party
 *  traffic may be illegal in your jurisdiction.
 *
 *  Board: any ESP32 dev board (tested pattern for arduino-esp32 core).
 * ============================================================================
 */

#include <WiFi.h>
#include <HTTPClient.h>
#include "esp_wifi.h"

// ---------------------------------------------------------------------------
// 1. CONFIG  -- edit these
// ---------------------------------------------------------------------------

// Set to 1 if your Wi-Fi is WPA2-Enterprise (username + password login,
// common on university / corporate networks). Set to 0 for a normal home
// network that just has a single password (WPA2-PSK).
#define USE_WPA2_ENTERPRISE 0

const char* ssid     = "YOUR_SSID";       // network the ESP32 uploads through
const char* password = "YOUR_PASSWORD";   // WPA2-PSK password  OR  enterprise password
const char* username = "YOUR_USERNAME";   // only used when USE_WPA2_ENTERPRISE == 1

// Where the Python dashboard is listening:
const char* serverURL = "http://10.10.40.9:5000/api/network-data";

#if USE_WPA2_ENTERPRISE
  // The header name changed between core versions. arduino-esp32 v3.x (IDF5)
  // uses esp_eap_client.h; older v2.x uses esp_wpa2.h. We try the new one
  // first and fall back automatically.
  #if __has_include("esp_eap_client.h")
    #include "esp_eap_client.h"
    #define EAP_NEW_API 1
  #else
    #include "esp_wpa2.h"
    #define EAP_NEW_API 0
  #endif
#endif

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
  String   subtype;     // human-readable subtype
  String   src;
  String   dst;
  String   bssid;
  int      channel;
  int      rssi;
  int      length;
  String   hexPreview;  // first HEX_PREVIEW_BYTES of the frame body
};

SnifferDevice devices[MAX_DEVICES];
AccessPoint   aps[MAX_APS];
RecentPacket  recent[MAX_RECENT];

int deviceCount = 0;
int apCount     = 0;
int recentHead  = 0;      // ring buffer write index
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

  // Bring the Wi-Fi stack up in STA mode. This calls esp_wifi_init() for us
  // internally -- do NOT call esp_wifi_init() again (that was a bug in the
  // original sketch and would return ESP_ERR_WIFI_INIT_STATE).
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

  // hop channels so we cover every network in range
  if (now - lastChannelHop > CHANNEL_HOP_INTERVAL) {
    hopChannel();
    lastChannelHop = now;
  }

  // recompute packets-per-second once a second
  if (now - lastRateCalc >= 1000) {
    unsigned long delta = totalPackets - packetsAtLastWindow;
    packetsPerSecond    = delta * 1000.0 / (now - lastRateCalc);
    packetsAtLastWindow = totalPackets;
    lastRateCalc        = now;
  }

  // upload to the server on schedule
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

  // ---- 802.11 Frame Control (byte 0 and byte 1) ----
  // byte0: protocol(2b) | type(2b) | subtype(4b)
  // byte1: toDS fromDS moreFrag retry pwr moreData protected order
  const uint8_t fcByte0 = frame[0];
  const uint8_t fcByte1 = frame[1];
  const uint8_t frameType    = (fcByte0 & 0x0C) >> 2;   // 0=mgmt 1=ctrl 2=data
  const uint8_t frameSubtype = (fcByte0 & 0xF0) >> 4;
  const bool toDS   = fcByte1 & 0x01;
  const bool fromDS = fcByte1 & 0x02;

  // Addresses. addr1@4 (RA), addr2@10 (TA), addr3@16.
  const uint8_t* addr1 = frame + 4;
  const uint8_t* addr2 = (len >= 16) ? frame + 10 : nullptr;
  const uint8_t* addr3 = (len >= 22) ? frame + 16 : nullptr;

  char macBuf[18];

  if (frameType == 0x00) {
    // -------- MANAGEMENT frame --------
    // Transmitter (addr2) is the sending station/AP; BSSID is addr3.
    if (addr2) {
      SnifferDevice* d = updateDevice(addr2, pkt->rx_ctrl.rssi, currentChannel, 'm');
      // Beacon (8) and probe-response (5) advertise an SSID -> record the AP.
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
    // -------- DATA frame --------
    // Figure out which address is the station and which is the BSSID,
    // based on the ToDS / FromDS bits.
    const uint8_t* staAddr   = nullptr;
    const uint8_t* bssidAddr = nullptr;
    if (!toDS && !fromDS)      { staAddr = addr2; bssidAddr = addr3; }   // ad-hoc
    else if (!toDS && fromDS)  { staAddr = addr1; bssidAddr = addr2; }   // AP -> STA
    else if (toDS && !fromDS)  { staAddr = addr2; bssidAddr = addr1; }   // STA -> AP
    else                       { staAddr = addr2; bssidAddr = addr1; }   // WDS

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
    // -------- CONTROL frame -------- (ACK, RTS, CTS...) often only addr1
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
  // Ignore broadcast/multicast as a "device"
  if (mac[0] & 0x01) return nullptr;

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
  dev->rssi     = (dev->rssi * 3 + rssi) / 4;   // smoothed RSSI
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
  if (ssid.length() > 0) ap->ssid = ssid;   // keep last non-empty SSID
  ap->channel  = channel;
  ap->rssi     = rssi;
  ap->packets++;
  ap->lastSeen = millis();
}

// Look up the SSID a given BSSID belongs to (for correlating a device
// to the network name it is connected to).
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
// Parse the SSID tag (element id 0) out of a management frame body.
// fixedFieldLen = bytes of fixed fields after the 24-byte header before the
// tagged parameters begin (12 for beacon/probe-resp, 0 for probe-req).
String parseSsid(const uint8_t* frame, int len, int fixedFieldLen) {
  int pos = 24 + fixedFieldLen;   // start of tagged parameters
  while (pos + 2 <= len) {
    uint8_t tagId  = frame[pos];
    uint8_t tagLen = frame[pos + 1];
    if (pos + 2 + tagLen > len) break;
    if (tagId == 0) {             // SSID element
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

// Store a compact record of the most recent packet (ring buffer).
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

  // Hex preview of the frame body (readable part of "packet content").
  int start = 24;                       // skip 802.11 header where possible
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

  // ---- devices ----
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

  // ---- access points ----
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

  // ---- recent packets (content preview) ----
  json += "\"recent_packets\":[";
  int emitted = 0;
  for (int k = 0; k < recentCount; k++) {
    // walk newest-first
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

  // Connect to the upload network.
  WiFi.mode(WIFI_MODE_STA);
#if USE_WPA2_ENTERPRISE
  WiFi.disconnect(true);
  delay(100);
  #if EAP_NEW_API
    esp_eap_client_set_identity((uint8_t*)username, strlen(username));
    esp_eap_client_set_username((uint8_t*)username, strlen(username));
    esp_eap_client_set_password((uint8_t*)password, strlen(password));
    esp_wifi_sta_enterprise_enable();
  #else
    esp_wifi_sta_wpa2_ent_set_identity((uint8_t*)username, strlen(username));
    esp_wifi_sta_wpa2_ent_set_username((uint8_t*)username, strlen(username));
    esp_wifi_sta_wpa2_ent_set_password((uint8_t*)password, strlen(password));
    esp_wifi_sta_wpa2_ent_enable();
  #endif
  WiFi.begin(ssid);
#else
  WiFi.begin(ssid, password);
#endif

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
  }

  // Disconnect and resume sniffing.
  WiFi.disconnect(true);
  delay(100);
  startSniffer();
}
