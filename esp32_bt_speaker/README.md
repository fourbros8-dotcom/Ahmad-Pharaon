# ESP32 → Bluetooth speaker (A2DP audio source)

Turn a **classic ESP32** into a Bluetooth audio source that connects to **your
own** Bluetooth speaker and plays audio through it — a sine-tone test first,
then real `.mp3` / `.wav` files copied onto a microSD card.

```
  ┌──────────────┐   audio files    ┌──────────────┐   A2DP (Bluetooth)   ┌──────────────┐
  │  microSD card │ ───────────────► │    ESP32      │ ───────────────────► │ your Bluetooth│
  │  (.mp3/.wav)  │   read over SPI   │  A2DP source  │   16-bit 44.1 kHz    │    speaker    │
  └──────────────┘                   └──────────────┘                      └──────────────┘
```

The ESP32 plays the exact role your **phone** plays when it streams to the
speaker (an A2DP *source* talking to an A2DP *sink*). This is ordinary,
intended use of devices you own — no jamming, no hijacking of anyone else's
hardware.

## The sketches

| Sketch | What it does | Needs the name? |
|--------|--------------|-----------------|
| [`../esp32_bt_scanner/esp32_bt_scanner.ino`](../esp32_bt_scanner/esp32_bt_scanner.ino) | Lists nearby Bluetooth Classic devices (name, MAC, RSSI) so you can identify your speaker | — |
| [`../esp32_bt_tone_test/esp32_bt_tone_test.ino`](../esp32_bt_tone_test/esp32_bt_tone_test.ino) | **Auto-connects** and plays a 440 Hz tone — run first to confirm the link | **No** |
| [`../esp32_bt_autoplay/esp32_bt_autoplay.ino`](../esp32_bt_autoplay/esp32_bt_autoplay.ino) | **Auto-connects** and plays `.wav` files from microSD (no decoder library) | **No** |
| [`esp32_bt_speaker.ino`](esp32_bt_speaker.ino) | Plays `.mp3` / `.wav` from microSD with full decoding | Yes (paste it from the scanner) |

## No pairing button, and you don't know the name?

That's the common case, and these sketches handle it — **without bypassing any
Bluetooth security** (nothing can force a speaker that refuses connections;
that protection is the whole point). The trick is simpler:

> A speaker that's **powered on and NOT connected to anything** is normally
> **discoverable and pairable on its own** — that's why your phone often sees it
> with no button press. So let the ESP32 do the discovery.

1. **Free the speaker:** turn your phone's Bluetooth **off** (or move it away) so
   the speaker isn't already occupied.
2. Power the speaker on near the ESP32.
3. Flash `esp32_bt_tone_test` (auto-connect) — it finds the first speaker and
   plays a tone. Then flash `esp32_bt_autoplay` to play your WAV files.
4. Want to lock onto one exact speaker? Run `esp32_bt_scanner`, copy the MAC,
   and paste it into `TARGET_MAC[]` in the auto-connect sketches.

If the speaker never shows up, it's almost certainly still connected to another
device — free it (step 1) and reset the ESP32.

## ⚠️ Board requirement (read this first)

A2DP audio needs **Bluetooth Classic (BR/EDR)**. Only the **original ESP32
(WROOM / WROVER)** has it.

| Chip | Bluetooth Classic / A2DP? |
|------|---------------------------|
| ESP32 (WROOM/WROVER) | ✅ Yes — use this |
| ESP32-S2 | ❌ No Bluetooth at all |
| ESP32-S3 / C3 / C6 / H2 | ❌ BLE only — **cannot** do A2DP |

On a BLE-only board these sketches will not connect (and may fail to compile).

## Libraries

Install via **Arduino IDE → Tools → Manage Libraries** unless noted:

- **ESP32-A2DP** — Phil Schatzmann (Library Manager)
- **arduino-audio-tools** — `pschatzmann/arduino-audio-tools` (Sketch → Include
  Library → Add .ZIP) *(file player only)*
- **arduino-libhelix** — `pschatzmann/arduino-libhelix`, the MP3 decoder (Add
  .ZIP) *(file player, MP3 only — WAV needs no decoder)*

Board settings that matter: select **ESP32 Dev Module** and set **Partition
Scheme → “Huge APP (3MB No OTA)”** (Bluetooth + the decoder are large).

## Wiring (microSD module → ESP32, file player only)

Default VSPI pins used in the sketch:

| SD module | ESP32 |
|-----------|-------|
| CS   | GPIO 5 |
| SCK  | GPIO 18 |
| MOSI | GPIO 23 |
| MISO | GPIO 19 |
| VCC  | 5V (or 3V3 per your module) |
| GND  | GND |

Change the `SD_*` `#define`s at the top of the sketch if you wire it
differently.

## Using it

1. Edit `SPEAKER_NAME` in the sketch to match the name your speaker advertises
   while pairing.
2. **Tone test:** upload `esp32_bt_tone_test.ino`, put the speaker in pairing
   mode, open Serial Monitor @ 115200. A tone means success.
3. **File player:** format a microSD as **FAT32**, copy audio files onto it,
   insert it, upload `esp32_bt_speaker.ino`. Files play in directory order.
4. For the most reliable playback, prepare files as 44.1 kHz stereo:
   ```
   ffmpeg -i input.mp3 -ar 44100 -ac 2 output.mp3
   # or a WAV (no decoder needed): set FILE_EXT="wav" and WAVDecoder in the sketch
   ffmpeg -i input.mp3 -ar 44100 -ac 2 output.wav
   ```

## Troubleshooting

- **Won't connect:** speaker must be in *pairing* mode and not already
  connected to your phone. Confirm `SPEAKER_NAME` matches exactly.
- **Compiles too big / crashes on boot:** use the **Huge APP** partition scheme.
- **`A2DPStream.h` not found:** older `arduino-audio-tools` versions use
  `#include "AudioLibs/A2DPStream.h"` and `#include "AudioCodecs/CodecMP3Helix.h"`
  (see the comment in the sketch).
- **SD init failed:** re-check wiring and that the card is FAT32; some modules
  want 5V on VCC.
- **Choppy audio:** use 44.1 kHz stereo source files (see `ffmpeg` above); very
  high-bitrate MP3s can starve the decoder.

> These sketches only connect to a speaker **you** name and control. Only pair
> with devices you own or are authorized to use.
