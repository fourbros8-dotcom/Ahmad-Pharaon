/*
 * ============================================================================
 *  ESP32  ->  YOUR Bluetooth speaker :  PLAY AUDIO FILES (MP3 / WAV) from SD
 * ============================================================================
 *
 *  Copy ("paste") audio files onto a microSD card from your computer, plug the
 *  card into an SD module wired to the ESP32, and the ESP32 streams them to
 *  your own Bluetooth speaker over A2DP - the same way your phone would.
 *
 *  The ESP32 is the A2DP *source*; your speaker is the A2DP *sink*. This is
 *  ordinary, intended use of hardware you own.
 *
 *  DON'T KNOW THE SPEAKER'S NAME / PAIRING BUTTON BROKEN?
 *    This MP3 player connects BY NAME. Either:
 *      - run ../esp32_bt_scanner to read the name off the air (no button), then
 *        paste it into SPEAKER_NAME below; or
 *      - use ../esp32_bt_autoplay, which AUTO-connects with NO name (WAV files).
 *
 *  ---------------------------------------------------------------------------
 *  HARDWARE (important):
 *    - CLASSIC ESP32 (WROOM / WROVER). NOT S2/S3/C3/C6/H2 - those are BLE-only
 *      and cannot do A2DP audio.
 *    - A microSD card module on the SPI pins below.
 *
 *  LIBRARIES (Arduino IDE -> Manage Libraries, or install the GitHub ZIPs):
 *    - "ESP32-A2DP"            by Phil Schatzmann        (Library Manager)
 *    - "arduino-audio-tools"   pschatzmann/arduino-audio-tools  (Add .ZIP)
 *    - "arduino-libhelix"      pschatzmann/arduino-libhelix     (Add .ZIP)
 *          ^ the MP3 decoder. Only needed for .mp3 files; WAV needs no decoder.
 *
 *  BOARD SETTINGS:
 *    - Board: "ESP32 Dev Module" (or your classic ESP32).
 *    - Partition Scheme: "Huge APP (3MB No OTA)"  <-- BT + decoder is large.
 *
 *  PREPARE YOUR FILES:
 *    - Format the microSD as FAT32.
 *    - Copy .mp3 (or .wav) files onto it. They play in directory order.
 *    - For rock-solid playback, 44100 Hz stereo files are ideal. Convert with:
 *        ffmpeg -i song.mp3 -ar 44100 -ac 2 song_out.mp3
 *      (or make a WAV:  ffmpeg -i song.mp3 -ar 44100 -ac 2 song.wav )
 * ============================================================================
 */

#include "AudioTools.h"
// NOTE: include paths below are for current arduino-audio-tools. If your
// (older) version can't find them, use instead:
//     #include "AudioLibs/A2DPStream.h"
//     #include "AudioCodecs/CodecMP3Helix.h"
#include "AudioTools/AudioLibs/A2DPStream.h"
#include "AudioTools/AudioCodecs/CodecMP3Helix.h"
#include "SD.h"
#include "SPI.h"

// ---------------------- EDIT THESE ----------------------
static const char *SPEAKER_NAME = "My Bluetooth Speaker"; // your speaker's BT name

#define SD_CS    5      // microSD module chip-select
#define SD_SCK   18
#define SD_MISO  19
#define SD_MOSI  23

static const char *START_DIR = "/";     // folder on the card to play from
static const char *FILE_EXT  = "mp3";   // "mp3" or "wav"
// --------------------------------------------------------

// Audio pipeline:  SD file  ->  decoder  ->  A2DP (Bluetooth) out
AudioSourceSD   source(START_DIR, FILE_EXT, SD_CS);
A2DPStream      out;
MP3DecoderHelix decoder;                 // for WAV, use:  WAVDecoder decoder;
AudioPlayer     player(source, out, decoder);

void setup() {
  Serial.begin(115200);
  delay(300);
  AudioLogger::instance().begin(Serial, AudioLogger::Warning);

  // --- microSD ---
  SPI.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  if (!SD.begin(SD_CS)) {
    Serial.println("SD init FAILED - check wiring and that the card is FAT32.");
    while (true) delay(1000);
  }
  Serial.println("SD OK.");

  // --- Bluetooth A2DP output ---
  auto cfg = out.defaultConfig(TX_MODE);
  cfg.name = SPEAKER_NAME;      // the ESP32 will search for & connect to this
  cfg.auto_reconnect = true;
  out.begin(cfg);

  // --- start playing ---
  player.setVolume(0.6);        // 0.0 .. 1.0
  player.begin();
  Serial.printf("Streaming files to \"%s\". Put it in pairing mode if needed.\n",
                SPEAKER_NAME);
}

void loop() {
  // Pumps audio from the file through the decoder to Bluetooth.
  // player.next() / player.previous() let you skip tracks if you add a button.
  player.copy();
}
