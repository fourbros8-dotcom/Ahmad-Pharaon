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

## Two sketches

| Sketch | What it does | When to use it |
|--------|--------------|----------------|
| [`../esp32_bt_tone_test/esp32_bt_tone_test.ino`](../esp32_bt_tone_test/esp32_bt_tone_test.ino) | Connects to your speaker and plays a steady 440 Hz tone | **Run first** to confirm pairing + streaming work |
| [`esp32_bt_speaker.ino`](esp32_bt_speaker.ino) | Streams `.mp3` / `.wav` files from a microSD card | Once the tone test works |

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
