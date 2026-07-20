/*
 * ============================================================================
 *  ESP32 -> YOUR Bluetooth speaker : AUTO-CONNECT CONNECTION TEST (sine tone)
 * ============================================================================
 *
 *  Run this FIRST. It AUTO-DISCOVERS a nearby Bluetooth speaker and connects
 *  to it WITHOUT you typing a name or pressing the speaker's pairing button.
 *  If you hear a steady 440 Hz "beeeep", the Bluetooth audio link works.
 *
 *  HOW THIS WORKS (and its one honest limit):
 *    The ESP32 performs a Bluetooth inquiry, finds devices that offer the
 *    audio-sink (A2DP) service, and connects to the first one it finds. It is
 *    NOT bypassing anything - it relies on the fact that a speaker which is ON
 *    and NOT currently connected to another device is normally discoverable and
 *    pairable on its own. If your speaker refuses to be discovered (e.g. it is
 *    still glued to your phone), no software can force it - turn the phone's
 *    Bluetooth OFF so the speaker is free.
 *
 *  BOARD: classic ESP32 (WROOM/WROVER). S2/S3/C3/C6/H2 = BLE-only, won't work.
 *  LIBRARY: "ESP32-A2DP" by Phil Schatzmann (Arduino Library Manager).
 *  PARTITION: Tools -> Partition Scheme -> "Huge APP (3MB No OTA)".
 * ============================================================================
 */

#include "BluetoothA2DPSource.h"
#include <math.h>
#include <string.h>

// OPTIONAL: once you know your speaker's MAC (from esp32_bt_scanner), paste it
// here to connect ONLY to that speaker. Leave all zeros to grab the first
// speaker found.  Example: {0x30,0x1F,0x9A,0x11,0x22,0x33}
static uint8_t TARGET_MAC[6] = {0, 0, 0, 0, 0, 0};

BluetoothA2DPSource a2dp_source;

static bool haveTarget() {
  for (int i = 0; i < 6; i++) if (TARGET_MAC[i]) return true;
  return false;
}

// Called for each audio device discovered. Return true to connect to it.
bool chooseSpeaker(const char *name, esp_bd_addr_t address, int rssi) {
  Serial.printf("Found speaker: %-20s  %02X:%02X:%02X:%02X:%02X:%02X  rssi=%d\n",
                (name && *name) ? name : "(no name)",
                address[0], address[1], address[2],
                address[3], address[4], address[5], rssi);
  if (haveTarget()) return memcmp(address, TARGET_MAC, 6) == 0;
  return true;  // no target set -> connect to the first speaker found
}

// ----- audio: a simple 440 Hz sine tone (16-bit stereo, 44100 Hz) -----
static const double SAMPLE_RATE = 44100.0;
static const double TONE_HZ     = 440.0;
static const double PHASE_INC   = 2.0 * M_PI * TONE_HZ / SAMPLE_RATE;
static double       phase       = 0.0;

int32_t provideAudio(Frame *frames, int32_t frameCount) {
  for (int32_t i = 0; i < frameCount; i++) {
    int16_t s = (int16_t)(sin(phase) * 8000);   // ~25% volume
    frames[i].channel1 = s;                      // left
    frames[i].channel2 = s;                      // right
    phase += PHASE_INC;
    if (phase >= 2.0 * M_PI) phase -= 2.0 * M_PI;
  }
  return frameCount;
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("Auto-searching for a Bluetooth speaker...");
  Serial.println("(make sure it's ON and not connected to your phone)");

  a2dp_source.set_ssid_callback(chooseSpeaker);  // pick device automatically
  a2dp_source.set_auto_reconnect(true);
  a2dp_source.start(provideAudio);               // note: NO name required
  a2dp_source.set_volume(80);                    // 0..127
}

void loop() {
  Serial.println(a2dp_source.is_connected()
                     ? "Connected - you should hear a tone."
                     : "Searching...");
  delay(2000);
}
