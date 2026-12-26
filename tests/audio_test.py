#!/usr/bin/env python3
"""Sample-exact sound timing for every codec, through the fake device (nothing is played).

    python tests/audio_test.py <ffmpeg.exe> [work dir]

Each file holds single-sample clicks at known times. The reference is what the same ffmpeg decodes, laid on the
timeline; the player's decoder + output must put the clicks on the same samples, from the start and after a seek.
"""
import subprocess
import sys
from pathlib import Path

CLICKS = [0.5, 1.3137, 2.75, 3.9]
SEEK = 2.0137  # in the middle of a packet for every codec here

# name, extension, rate, encoder arguments, tolerance from the start / after a seek (samples at 48 kHz)
# 0 = every sample equal (lossless at the device's rate). Matroska and ASF stamp whole milliseconds, which shows after a
# seek (Opus twice: its 6.5 ms codec delay is rounded too).
CASES = [
    ("aac", "mp4", 48000, ["-c:a", "aac"], 1, 1),
    ("aac_mkv", "mkv", 48000, ["-c:a", "aac"], 24, 24),
    ("aac_ts", "ts", 48000, ["-c:a", "aac"], 1, 1),
    ("mp3", "mp3", 44100, ["-c:a", "libmp3lame"], 1, 1),
    ("mp3_mkv", "mkv", 48000, ["-c:a", "libmp3lame"], 24, 24),
    ("opus", "webm", 48000, ["-c:a", "libopus"], 24, 48),
    ("vorbis", "ogg", 44100, ["-c:a", "libvorbis"], 1, 1),
    ("ac3", "mkv", 48000, ["-c:a", "ac3"], 24, 24),
    ("eac3", "mkv", 48000, ["-c:a", "eac3"], 24, 24),
    ("truehd", "mkv", 48000, ["-c:a", "truehd", "-strict", "-2"], 24, 24),
    ("dts", "mkv", 48000, ["-c:a", "dca", "-strict", "-2"], 24, 24),
    ("flac", "flac", 48000, ["-c:a", "flac"], 0, 0),
    ("flac_44k", "flac", 44100, ["-c:a", "flac"], 1, 1),
    ("alac", "m4a", 48000, ["-c:a", "alac"], 0, 0),
    ("pcm_s16", "wav", 48000, ["-c:a", "pcm_s16le"], 0, 0),
    ("pcm_s24_mkv", "mkv", 48000, ["-c:a", "pcm_s24le"], 24, 24),
    ("wmav1", "wma", 48000, ["-c:a", "wmav1"], 24, 24),
    ("wmav2", "wma", 48000, ["-c:a", "wmav2"], 24, 24),
]


def run(args):
    subprocess.run([str(a) for a in args], check=True)


def main():
    ffmpeg = sys.argv[1]
    root = Path(__file__).resolve().parent.parent
    work = Path(sys.argv[2]) if len(sys.argv) > 2 else root / "build" / "audio_test_files"
    work.mkdir(parents=True, exist_ok=True)
    exe = root / "build" / "audio_test.exe"
    quiet = [ffmpeg, "-y", "-hide_banner", "-loglevel", "error"]
    bad = []
    for name, ext, rate, encoder, tolerance, seek_tolerance in CASES:
        media = work / f"{name}.{ext}"
        clicks = "+".join(f"eq(n,{round(t * rate)})" for t in CLICKS)
        tone = f"0.8*({clicks})+0.02*sin(2764*t)"  # the faint tone makes a shift visible everywhere
        source = f"aevalsrc='{tone}|{tone}':s={rate}:d=4.5"
        run(quiet + ["-f", "lavfi", "-i", source, *encoder, media])
        ref = work / f"{name}.f32"
        run(quiet + ["-i", media, "-map", "0:a", "-af", "aresample=48000:first_pts=0", "-ac", "2", "-f", "f32le", ref])
        for seek, allowed in ((0, tolerance), (SEEK, seek_tolerance)):
            print(f"{name}, seek {seek}", flush=True)
            if subprocess.run([str(exe), "file", str(media), str(ref), str(seek), str(allowed), *map(str, CLICKS)]).returncode:
                bad.append(f"{name} seek {seek}")
    print("audio_test.py: " + ("FAILED: " + ", ".join(bad) if bad else "ok"))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
