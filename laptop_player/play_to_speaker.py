#!/usr/bin/env python3
"""
play_to_speaker.py  -  play audio files to YOUR Bluetooth speaker from a laptop.

WHY THERE'S NO "SPEAKER NAME" TO HARD-CODE, AND AN HONEST NOTE ON "ANY SPEAKER"
------------------------------------------------------------------------------
A laptop can only send audio to a Bluetooth speaker that is ALREADY PAIRED and
CONNECTED to it. The operating system will NOT let a program stream to some
random nearby speaker it has never paired with -- that's a Bluetooth privacy
protection (the same thing that stops other people playing sounds through your
speaker), not a limit of this script. So this script does not "scan the area"
or connect to arbitrary devices; it plays to a speaker YOU have paired.

The one-time setup that replaces the broken pairing button:
    1. Open your OS Bluetooth settings and pair the speaker ONCE. If its button
       is broken but the speaker is powered on and not connected to anything, it
       is usually discoverable on its own and will pair fine.
    2. After that it's just a normal audio output device -- this script lists it
       and plays your files to it. No name is baked into the code.

USAGE
-----
    python play_to_speaker.py --list                 # show output devices
    python play_to_speaker.py --folder ./sounds      # play a folder of files
    python play_to_speaker.py song1.mp3 song2.wav    # play specific files
    python play_to_speaker.py --device "JBL" a.wav   # play to device matching "JBL"
    python play_to_speaker.py --loop --folder ./sounds
If you set the speaker as your system's DEFAULT output, you don't even need
--device; just run with your files.

INSTALL
-------
    pip install sounddevice soundfile numpy
    # optional, only if you want to play .mp3/.m4a directly:
    pip install pydub          # and install ffmpeg (https://ffmpeg.org)
"""

import argparse
import os
import sys

try:
    import numpy as np
    import sounddevice as sd
except ImportError:
    sys.exit("Missing packages. Run:  pip install sounddevice soundfile numpy")

AUDIO_EXTS = (".wav", ".flac", ".ogg", ".aiff", ".mp3", ".m4a", ".aac")


def list_output_devices():
    """Print every output device the OS exposes (paired BT speakers included)."""
    print("Output devices (a paired Bluetooth speaker appears here):\n")
    default_out = sd.default.device[1]
    for idx, dev in enumerate(sd.query_devices()):
        if dev["max_output_channels"] > 0:
            mark = "  <- default" if idx == default_out else ""
            print(f"  [{idx:2d}] {dev['name']}{mark}")
    print("\nTip: run again with  --device \"<part of the name>\"  to target one.")


def pick_device(name_filter):
    """Return an output device index whose name contains name_filter, else None."""
    if not name_filter:
        return None  # use system default output
    wanted = name_filter.lower()
    for idx, dev in enumerate(sd.query_devices()):
        if dev["max_output_channels"] > 0 and wanted in dev["name"].lower():
            print(f"Using output device [{idx}] {dev['name']}")
            return idx
    sys.exit(f'No output device matches "{name_filter}". Try --list.')


def load_audio(path):
    """Load an audio file to (float32 frames x channels, samplerate)."""
    try:
        import soundfile as sf
        data, sr = sf.read(path, dtype="float32", always_2d=True)
        return data, sr
    except Exception:
        # Fallback for formats soundfile can't read (e.g. mp3/m4a) via pydub.
        try:
            from pydub import AudioSegment
        except ImportError:
            raise RuntimeError(
                f"Can't read {os.path.basename(path)} directly.\n"
                f"  Either convert it to WAV:\n"
                f"      ffmpeg -i \"{path}\" -ar 44100 -ac 2 \"{path}.wav\"\n"
                f"  or install mp3 support:  pip install pydub  (plus ffmpeg)"
            )
        seg = AudioSegment.from_file(path)
        samples = np.array(seg.get_array_of_samples())
        ch = seg.channels
        samples = samples.reshape((-1, ch)) if ch > 1 else samples.reshape((-1, 1))
        max_val = float(1 << (8 * seg.sample_width - 1))
        return samples.astype(np.float32) / max_val, seg.frame_rate


def gather_files(args):
    files = list(args.files)
    if args.folder:
        for name in sorted(os.listdir(args.folder)):
            if name.lower().endswith(AUDIO_EXTS):
                files.append(os.path.join(args.folder, name))
    if not files and os.path.isdir("sounds"):
        files = [os.path.join("sounds", f) for f in sorted(os.listdir("sounds"))
                 if f.lower().endswith(AUDIO_EXTS)]
    return files


def play(files, device, loop):
    while True:
        for path in files:
            try:
                data, sr = load_audio(path)
            except Exception as e:
                print(f"Skipping {path}: {e}")
                continue
            print(f"Playing: {os.path.basename(path)}  ({sr} Hz)")
            try:
                sd.play(data, sr, device=device)
                sd.wait()
            except Exception as e:
                sys.exit(f"Playback failed: {e}\nIs the speaker connected? Try --list.")
        if not loop:
            break
    print("Done.")


def main():
    p = argparse.ArgumentParser(description="Play audio files to a paired Bluetooth speaker.")
    p.add_argument("files", nargs="*", help="audio files to play")
    p.add_argument("--folder", help="play every audio file in this folder")
    p.add_argument("--device", help="substring of the output device (speaker) name")
    p.add_argument("--list", action="store_true", help="list output devices and exit")
    p.add_argument("--loop", action="store_true", help="repeat the playlist forever")
    args = p.parse_args()

    if args.list:
        list_output_devices()
        return

    files = gather_files(args)
    if not files:
        sys.exit("No audio files given. Use --folder DIR, pass filenames, or "
                 "make a ./sounds folder. See --help.")

    device = pick_device(args.device)
    print("Make sure your Bluetooth speaker is connected to this laptop first "
          "(pair it once in the OS Bluetooth settings).\n")
    play(files, device, args.loop)


if __name__ == "__main__":
    main()
