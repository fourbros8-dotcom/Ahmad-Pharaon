/*
 * ============================================================================
 *  ESP32  ->  YOUR Bluetooth speaker :  CONNECTION TEST (plays a sine tone)
 * ============================================================================
 *
 *  Run this FIRST. It proves the ESP32 can find, pair with, and stream audio
 *  to your own speaker before you bother with SD cards and audio files.
 *  If you hear a steady 440 Hz "beeeep", the Bluetooth audio link works.
 *
 *  The ESP32 acts as an A2DP *source* - exactly the role your phone plays.
 *  Your speaker is the A2DP *sink*. This is normal, intended Bluetooth use of
 *  a device you own; it is not jamming or hijacking anything.
 *
 *  ---------------------------------------------------------------------------
 *  HARDWARE (important):
 *    Requires a CLASSIC ESP32 (ESP32-WROOM / ESP32-WROVER) which has
 *    Bluetooth Classic / BR-EDR. The ESP32-S2, S3, C3, C6 and H2 are
 *    BLE-only and CANNOT act as an A2DP source - this will not work on them.
 *
 *  LIBRARY:
 *    Arduino IDE -> Tools -> Manage Libraries -> search "ESP32-A2DP"
 *    (by Phil Schatzmann) and install it.
 *
 *  BOARD SETTINGS that matter:
 *    - Select an "ESP32 Dev Module" (or your classic ESP32 board).
 *    - Partition Scheme: use one WITH Bluetooth, e.g. "Huge APP" or the
 *      default. If you see "sketch too big", pick "Huge APP (3MB No OTA)".
 *
 *  HOW TO USE:
 *    1. Put SPEAKER_NAME below to match your speaker's Bluetooth name.
 *    2. Put your speaker into pairing mode.
 *    3. Upload this sketch. Open Serial Monitor @ 115200 to watch it connect.
 * ============================================================================
 */

#include "BluetoothA2DPSource.h"
#include <math.h>

// >>> EDIT THIS: the exact Bluetooth name your speaker shows when pairing <<<
static const char *SPEAKER_NAME = "My Bluetooth Speaker";

BluetoothA2DPSource a2dp_source;

// A2DP delivers 16-bit stereo PCM at 44100 Hz by default.
static const double SAMPLE_RATE = 44100.0;
static const double TONE_HZ     = 440.0;               // musical note A4
static const double PHASE_INC   = 2.0 * M_PI * TONE_HZ / SAMPLE_RATE;
static double       phase       = 0.0;

// The Bluetooth stack calls this whenever it needs more audio.
// Fill `frames` with `frameCount` stereo samples and return how many you wrote.
// Keep it fast and non-blocking - it runs on the audio task.
int32_t provideAudio(Frame *frames, int32_t frameCount) {
  for (int32_t i = 0; i < frameCount; i++) {
    int16_t sample = (int16_t)(sin(phase) * 8000);     // ~25% amplitude
    frames[i].channel1 = sample;                        // left
    frames[i].channel2 = sample;                        // right
    phase += PHASE_INC;
    if (phase >= 2.0 * M_PI) phase -= 2.0 * M_PI;
  }
  return frameCount;
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.printf("Looking for speaker \"%s\" - put it in pairing mode...\n",
                SPEAKER_NAME);

  a2dp_source.set_auto_reconnect(true);
  a2dp_source.start(SPEAKER_NAME, provideAudio);
  a2dp_source.set_volume(80);                           // 0..127
}

void loop() {
  Serial.println(a2dp_source.is_connected() ? "Connected - you should hear a tone."
                                            : "Not connected yet...");
  delay(2000);
}
