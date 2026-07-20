# Laptop → Bluetooth speaker audio player

`play_to_speaker.py` plays your sound files through a Bluetooth speaker from a
laptop (Windows / macOS / Linux). No speaker name is baked into the code — you
pair the speaker once in the OS and the script plays to it.

## Why there's no "connect to any speaker in the area"

A laptop can only send audio to a speaker that is **already paired and connected
to it**. The OS will not let a program stream to a random nearby speaker it has
never paired with — that's a Bluetooth privacy protection (the same one that
stops other people playing sounds through your speaker), not a limitation of
this script. So the script plays to a speaker **you** paired; it does not scan
for or connect to arbitrary devices.

If your speaker's pairing button is broken: a speaker that's powered on and not
already connected to something is normally discoverable on its own, so the
one-time OS pairing usually works without the button.

## Setup

```bash
pip install sounddevice soundfile numpy
# optional, only for .mp3 / .m4a playback:
pip install pydub          # also install ffmpeg: https://ffmpeg.org
```

Then pair the speaker once:
- **Windows:** Settings → Bluetooth & devices → Add device.
- **macOS:** System Settings → Bluetooth → connect the speaker.
- **Linux:** `bluetoothctl` → `scan on`, `pair <MAC>`, `connect <MAC>` (or use
  your desktop's Bluetooth applet).

## Use

```bash
python play_to_speaker.py --list                 # see output devices
python play_to_speaker.py --folder ./sounds      # play a folder
python play_to_speaker.py song.mp3 clip.wav      # play specific files
python play_to_speaker.py --device "JBL" a.wav   # target a device by name
python play_to_speaker.py --loop --folder ./sounds
```

If you set the speaker as your **default** output device in the OS, you can drop
`--device` entirely — just pass your files.

## Notes

- WAV/FLAC/OGG work out of the box (via `soundfile`). MP3/M4A need `pydub` +
  `ffmpeg`, or convert first: `ffmpeg -i in.mp3 -ar 44100 -ac 2 out.wav`.
- If playback fails, run `--list` to confirm the speaker shows up as an output
  device — if it doesn't, it isn't connected to the laptop yet.
