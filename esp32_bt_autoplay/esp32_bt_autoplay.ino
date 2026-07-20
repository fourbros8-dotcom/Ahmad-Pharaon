/*
 * ============================================================================
 *  ESP32 -> YOUR Bluetooth speaker : AUTO-CONNECT + PLAY WAV FILES from SD
 * ============================================================================
 *
 *  No speaker name to type, no pairing button to press. The ESP32:
 *    1. auto-discovers a nearby Bluetooth speaker and connects to it, and
 *    2. streams .wav files from a microSD card to it, on a loop.
 *
 *  This uses WAV (uncompressed PCM) so NO decoder library is needed - only the
 *  ESP32-A2DP library. That keeps things small and reliable. (If you'd rather
 *  play MP3s, use ../esp32_bt_speaker/esp32_bt_speaker.ino instead.)
 *
 *  HONEST LIMIT: auto-connect works because an idle speaker (ON, not connected
 *  to your phone) is normally discoverable on its own. If the speaker refuses
 *  to be discovered, no code can force it - free it from your phone first.
 *
 *  ---------------------------------------------------------------------------
 *  BOARD: classic ESP32 (WROOM/WROVER). S2/S3/C3/C6/H2 = BLE-only, won't work.
 *  LIBRARY: "ESP32-A2DP" by Phil Schatzmann (Arduino Library Manager).
 *  PARTITION: Tools -> Partition Scheme -> "Huge APP (3MB No OTA)".
 *
 *  PREPARE THE AUDIO ("paste your files"):
 *    - Format a microSD card as FAT32.
 *    - Put 16-bit / 44.1 kHz / stereo WAV files on it. Convert anything with:
 *          ffmpeg -i song.mp3 -ar 44100 -ac 2 -sample_fmt s16 song.wav
 *    - This sketch plays the FIRST .wav it finds in the root folder, looping.
 * ============================================================================
 */

#include "BluetoothA2DPSource.h"
#include "SD.h"
#include "SPI.h"
#include <string.h>

// ----------------------------- WIRING (microSD) -----------------------------
#define SD_CS    5
#define SD_SCK   18
#define SD_MISO  19
#define SD_MOSI  23

// OPTIONAL: lock onto ONE speaker by MAC (from esp32_bt_scanner). All zeros =
// connect to the first speaker discovered.  e.g. {0x30,0x1F,0x9A,0x11,0x22,0x33}
static uint8_t TARGET_MAC[6] = {0, 0, 0, 0, 0, 0};
// ----------------------------------------------------------------------------

BluetoothA2DPSource a2dp_source;
File     wav;
uint16_t wavChannels = 2;
uint32_t wavSampleRate = 44100;
uint16_t wavBits = 16;
uint32_t wavDataStart = 44;    // byte offset where PCM samples begin
bool     wavReady = false;

// ---- pick the speaker automatically ----
static bool haveTarget() {
  for (int i = 0; i < 6; i++) if (TARGET_MAC[i]) return true;
  return false;
}
bool chooseSpeaker(const char *name, esp_bd_addr_t address, int rssi) {
  Serial.printf("Found speaker: %-20s  %02X:%02X:%02X:%02X:%02X:%02X  rssi=%d\n",
                (name && *name) ? name : "(no name)",
                address[0], address[1], address[2],
                address[3], address[4], address[5], rssi);
  if (haveTarget()) return memcmp(address, TARGET_MAC, 6) == 0;
  return true;
}

// ---- little helpers to read a WAV header (handles extra chunks) ----
static uint32_t rd32(File &f) { uint8_t b[4]; f.read(b, 4); return b[0]|(b[1]<<8)|(b[2]<<16)|((uint32_t)b[3]<<24); }
static uint16_t rd16(File &f) { uint8_t b[2]; f.read(b, 2); return b[0]|(b[1]<<8); }

// Open the first *.wav in root and position at the PCM data. Returns true on ok.
bool openFirstWav() {
  File root = SD.open("/");
  if (!root) return false;
  for (File entry = root.openNextFile(); entry; entry = root.openNextFile()) {
    String n = String(entry.name());
    n.toLowerCase();
    if (!entry.isDirectory() && n.endsWith(".wav")) {
      String path = String("/") + entry.name();
      entry.close();
      wav = SD.open(path.c_str(), FILE_READ);
      if (!wav) continue;

      char tag[4];
      wav.read((uint8_t *)tag, 4);                 // "RIFF"
      if (memcmp(tag, "RIFF", 4) != 0) { wav.close(); continue; }
      rd32(wav);                                    // file size
      wav.read((uint8_t *)tag, 4);                 // "WAVE"
      if (memcmp(tag, "WAVE", 4) != 0) { wav.close(); continue; }

      // walk sub-chunks: fmt , data, ...
      while (wav.available()) {
        char id[4]; wav.read((uint8_t *)id, 4);
        uint32_t sz = rd32(wav);
        if (memcmp(id, "fmt ", 4) == 0) {
          rd16(wav);                                // audio format
          wavChannels   = rd16(wav);
          wavSampleRate = rd32(wav);
          rd32(wav);                                // byte rate
          rd16(wav);                                // block align
          wavBits       = rd16(wav);
          for (uint32_t k = 16; k < sz; k++) wav.read(); // skip any extra fmt
        } else if (memcmp(id, "data", 4) == 0) {
          wavDataStart = wav.position();
          Serial.printf("WAV: %s  %u Hz, %u ch, %u-bit\n",
                        path.c_str(), wavSampleRate, wavChannels, wavBits);
          if (wavSampleRate != 44100)
            Serial.println("  (warning: not 44100 Hz -> pitch/speed will be off)");
          root.close();
          wavReady = true;
          return true;
        } else {
          for (uint32_t k = 0; k < sz; k++) wav.read();  // skip unknown chunk
        }
      }
      wav.close();
    } else {
      entry.close();
    }
  }
  root.close();
  return false;
}

void restartWav() { if (wavReady) wav.seek(wavDataStart); }

// ---- audio callback: feed PCM from the WAV to Bluetooth (44.1k stereo out) --
int32_t provideAudio(Frame *frames, int32_t frameCount) {
  if (!wavReady) { memset(frames, 0, frameCount * sizeof(Frame)); return frameCount; }

  if (wavBits == 16 && wavChannels == 2) {
    int32_t need = frameCount * 4;                       // 4 bytes / stereo frame
    int32_t got  = wav.read((uint8_t *)frames, need);
    if (got < need) {                                    // hit end -> loop
      restartWav();
      wav.read(((uint8_t *)frames) + got, need - got);
    }
  } else if (wavBits == 16 && wavChannels == 1) {        // mono -> duplicate
    for (int32_t i = 0; i < frameCount; i++) {
      int16_t s;
      if (wav.read((uint8_t *)&s, 2) < 2) { restartWav(); wav.read((uint8_t *)&s, 2); }
      frames[i].channel1 = s;
      frames[i].channel2 = s;
    }
  } else {
    memset(frames, 0, frameCount * sizeof(Frame));       // unsupported format
  }
  return frameCount;
}

void setup() {
  Serial.begin(115200);
  delay(300);

  SPI.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  if (!SD.begin(SD_CS)) {
    Serial.println("SD init FAILED - check wiring and that the card is FAT32.");
    while (true) delay(1000);
  }
  if (!openFirstWav()) {
    Serial.println("No .wav file found on the SD card root. Add one and reset.");
    while (true) delay(1000);
  }

  Serial.println("Auto-searching for a Bluetooth speaker...");
  Serial.println("(make sure it's ON and not connected to your phone)");
  a2dp_source.set_ssid_callback(chooseSpeaker);
  a2dp_source.set_auto_reconnect(true);
  a2dp_source.start(provideAudio);          // NO name required
  a2dp_source.set_volume(90);               // 0..127
}

void loop() {
  Serial.println(a2dp_source.is_connected() ? "Playing to speaker." : "Searching...");
  delay(3000);
}
