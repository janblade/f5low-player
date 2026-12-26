#!/usr/bin/env python3
"""Our subtitle pictures (drawn by the GPU pass) against ffmpeg's own, and a sheet of them. No window.

    python tests/subs_test.py <ffmpeg.exe> [work dir] [case name...]

Needs numpy and Pillow. Writes <work>/sheet.png. GPU: run it through tools/gpulock.sh.
"""
import re
import struct
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent.parent
EXE = ROOT / "build" / "subs_test.exe"
FFMPEG = WORK = None
ROWS, FAILED = [], []


def ffmpeg(*args):
    subprocess.run([FFMPEG, "-y", "-hide_banner", "-loglevel", "error", *map(str, args)], check=True, cwd=WORK)


def ass_time(t):
    return f"{int(t // 3600)}:{int(t // 60 % 60):02}:{t % 60:05.2f}"


def ass(name, events, play=(1280, 720), font="Arial", encoding="utf-8"):
    head = f"""[Script Info]
ScriptType: v4.00+
PlayResX: {play[0]}
PlayResY: {play[1]}
ScaledBorderAndShadow: yes
YCbCr Matrix: None

[V4+ Styles]
Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding
Style: Default,{font},56,&H00FFFFFF,&H000080FF,&H00202080,&H80000000,0,0,0,0,100,100,0,0,1,3,2,2,30,30,30,1

[Events]
Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text
"""
    lines = "".join(f"Dialogue: 0,{ass_time(a)},{ass_time(b)},Default,,0,0,0,,{text}\n" for a, b, text in events)
    (WORK / name).write_text(head + lines, encoding=encoding)
    return name


def srt(name, events, encoding="utf-8"):
    stamp = lambda t: f"{int(t // 3600):02}:{int(t // 60 % 60):02}:{int(t % 60):02},{round(t % 1 * 1000):03}"
    text = "".join(f"{i + 1}\n{stamp(a)} --> {stamp(b)}\n{s}\n\n" for i, (a, b, s) in enumerate(events))
    (WORK / name).write_text(text, encoding=encoding)
    return name


def ours(tag, times, *options, media=None):
    prefix = WORK / f"ours_{tag}"
    args = [str(EXE), "render", str(WORK / media) if media else "-", str(prefix), *map(str, options), *map(str, times)]
    done = subprocess.run(args, capture_output=True, text=True, cwd=WORK)
    if done.returncode:
        raise RuntimeError(f"{tag}: {done.stdout}{done.stderr}")
    return [np.asarray(Image.open(f"{prefix}_{i}.ppm").convert("RGB")) for i in range(len(times))]


def theirs(tag, t, filters, size, back="black"):
    out = f"ref_{tag}.png"
    ffmpeg("-f", "lavfi", "-i",
           # range=pc: else ffmpeg draws white as 235
           f"color={back}:s={size[0]}x{size[1]}:r=1:d=1,format=rgb24,setparams=range=pc,setpts=PTS+{t}/TB,{filters}",
           "-frames:v", 1, out)
    return np.asarray(Image.open(WORK / out).convert("RGB"))


def bitmap_ref(tag, t, source, size):
    """ffmpeg's decoded picture subtitle over black."""
    out = f"ref_{tag}.png"
    ffmpeg("-f", "lavfi", "-i", f"color=black:s={size[0]}x{size[1]}:r=25:d={t + 1}", "-i", source, "-filter_complex",
           "[0:v]format=rgb24[b];[b][1:s]overlay=format=rgb", "-ss", t, "-frames:v", 1, out)
    return np.asarray(Image.open(WORK / out).convert("RGB"))


def box(picture, back=0):
    y, x = np.nonzero((np.abs(picture.astype(int) - back) > 24).any(axis=2))
    return (int(x.min()), int(y.min()), int(x.max()) + 1, int(y.max()) + 1) if len(x) else None


def check(name, ok, detail=""):
    print(f"{'ok  ' if ok else 'FAIL'} {name}  {detail}", flush=True)
    if not ok:
        FAILED.append(name)


def compare(name, a, b, back=0, mean=6.0, edge=2, label=("ours", "ffmpeg")):
    """Where either shows something: the mean difference, and the two bounding boxes."""
    shown = (np.abs(a.astype(int) - back) > 8).any(axis=2) | (np.abs(b.astype(int) - back) > 8).any(axis=2)
    d = np.abs(a.astype(int) - b.astype(int)).max(axis=2)
    m = float(d[shown].mean()) if shown.any() else 0.0
    ba, bb = box(a, back), box(b, back)
    ok = ba is not None and bb is not None and max(abs(p - q) for p, q in zip(ba, bb)) <= edge and m <= mean
    check(name, ok, f"mean {m:.2f}, boxes {ba} {bb}")
    diff = np.clip(np.abs(a.astype(int) - b.astype(int)) * 4, 0, 255).astype(np.uint8)
    ROWS.append((name, [(label[0], a), (label[1], b), ("difference x4", diff)], back))


def show(name, pictures, back=0):
    ROWS.append((name, pictures, back))


# ---- picture subtitles

def sup(name, events, canvas=(1280, 720)):
    """A PGS file: events of (start, end, x, y, index image, palette [(r, g, b, a)], forced)."""
    out = bytearray()

    def segment(t, kind, body):
        out.extend(b"PG" + struct.pack(">IIBH", round(t * 90000), 0, kind, len(body)) + body)

    def display(t, number, image, x, y, palette, forced):
        w, h = canvas
        pcs = struct.pack(">HHBHBBBB", w, h, 0x10, number, 0x80, 0, 0, 1 if image is not None else 0)
        if image is not None:
            pcs += struct.pack(">HBBHH", 0, 0, 0x40 if forced else 0, x, y)
        segment(t, 0x16, pcs)
        if image is not None:
            entries = b""
            for i, (r, g, b, a) in enumerate(palette):  # BT.709 limited, as the decoder reads HD
                luma = 16 + 0.1826 * r + 0.6142 * g + 0.0620 * b
                cb = 128 - 0.1006 * r - 0.3386 * g + 0.4392 * b
                cr = 128 + 0.4392 * r - 0.3989 * g - 0.0403 * b
                entries += bytes([i, round(luma), round(cr), round(cb), a])
            segment(t, 0x14, b"\0\0" + entries)
            rle = bytearray()
            for row in image:
                for run in re.finditer(rb"(.)\1*", bytes(row), re.S):
                    color, n = run.group()[0], len(run.group())
                    if color and n < 3:
                        rle += bytes([color]) * n
                    else:
                        flags = (0x80 if color else 0) | (0x40 if n > 63 else 0)
                        rle += bytes([0, flags | (n >> 8 if n > 63 else n)]) + (bytes([n & 255]) if n > 63 else b"")
                        rle += bytes([color]) if color else b""
                rle += b"\0\0"
            size = len(rle) + 4
            segment(t, 0x15, struct.pack(">HBB", 0, 0, 0xC0) + size.to_bytes(3, "big")
                    + struct.pack(">HH", image.shape[1], image.shape[0]) + rle)
        segment(t, 0x80, b"")

    for n, (start, end, x, y, image, palette, forced) in enumerate(events):
        display(start, 2 * n, image, x, y, palette, forced)
        display(end, 2 * n + 1, None, 0, 0, palette, False)
    (WORK / name).write_bytes(out)
    return name


def words(w, h, text, size):
    """Text as palette indices: 0 clear, 1 white, 2 black edge, 3 yellow, 4 half transparent blue."""
    image = Image.new("L", (w, h), 0)
    draw = ImageDraw.Draw(image)
    draw.rectangle((0, h - 14, w - 1, h - 1), fill=4)
    font = ImageFont.truetype("C:/Windows/Fonts/arialbd.ttf", size)
    draw.fontmode = "1"
    draw.text((w // 2, h // 2 - 6), text, font=font, fill=1, anchor="mm", stroke_width=3, stroke_fill=2)
    draw.rectangle((4, 4, 34, 34), fill=3)
    return np.asarray(image)


PALETTE = [(0, 0, 0, 0), (235, 235, 235, 255), (0, 0, 0, 255), (235, 200, 0, 255), (0, 40, 220, 128)]


def vobsub(source_mkv, name, canvas, start_ms):
    """An .idx and .sub from the DVD packet in source_mkv (ffmpeg has no muxer for them)."""
    ffmpeg("-i", source_mkv, "-map", "0:s", "-frames:s", 1, "-c", "copy", "-f", "data", "spu.bin")
    spu = (WORK / "spu.bin").read_bytes()
    info = subprocess.run([str(Path(FFMPEG).with_name("ffprobe.exe")), "-v", "error", "-select_streams", "s:0",
                           "-show_streams", "-show_data", "-of", "json", str(WORK / source_mkv)],
                          capture_output=True, text=True, check=True).stdout
    dump = "".join(re.findall(r"\\n[0-9a-f]{8}: ((?:[0-9a-f]{2,4} )+)", info.split('"extradata"')[1]))
    extradata = bytes.fromhex(dump.replace(" ", "")).decode("latin-1")
    pack = b"\0\0\1\xba" + bytes([0x44, 0, 4, 0, 4, 1, 1, 0x89, 0xC3, 0xF8])
    pts = start_ms * 90
    stamp = bytes([0x21 | (pts >> 29 & 0x0E), pts >> 22 & 255, 1 | (pts >> 14 & 0xFE), pts >> 7 & 255, 1 | (pts << 1 & 0xFE)])
    data, out, first = spu, bytearray(), True
    while data:
        head = (b"\x81\x80\x05" + stamp if first else b"\x81\x00\x00") + b"\x20"
        take = 2048 - len(pack) - 6 - len(head)
        piece, data = data[:take], data[take:]
        body = head + piece
        sector = pack + b"\0\0\1\xbd" + struct.pack(">H", len(body)) + body
        spare = 2048 - len(sector)
        if spare >= 6:
            sector += b"\0\0\1\xbe" + struct.pack(">H", spare - 6) + b"\xff" * (spare - 6)
        out += sector.ljust(2048, b"\xff")
        first = False
    (WORK / f"{name}.sub").write_bytes(out)
    seconds = start_ms // 1000
    (WORK / f"{name}.idx").write_text(
        "# VobSub index file, v7 (do not modify this line!)\n" + extradata.strip("\0").strip()
        + f"\nlangidx: 0\nid: en, index: 0\ntimestamp: 00:00:{seconds:02}:{start_ms % 1000:03}, filepos: 000000000\n",
        encoding="latin-1")
    return f"{name}.idx"


# ---- cases

def case_position():
    f = ass("position.ass", [(1, 9, r"{\an7\pos(40,40)}Top left"), (1, 9, r"{\an5\pos(640,360)\c&H00FFFF&}Middle"),
                             (1, 9, r"{\an3\pos(1240,680)\fs80}Bottom right"), (1, 9, "Plain line at the bottom"),
                             (1, 9, r"{\an1\pos(100,520)\p1}m 0 0 l 200 0 200 80 0 80{\p0}")])
    compare("position + drawing", ours("position", [2], "--sub", f)[0], theirs("position", 2, f"ass={f}", (1280, 720)))


def case_blend():
    f = ass("blend.ass", [(1, 9, r"{\an5\fs120\alpha&H80&}Half through"), (1, 9, r"{\fs90\bord8\3a&H60&}Soft edge")])
    compare("premultiplied over grey", ours("blend", [2], "--sub", f, "--back", 128)[0],
            theirs("blend", 2, f"ass={f}", (1280, 720), "0x808080"), back=128)


def case_karaoke():
    f = ass("karaoke.ass", [(1, 9, r"{\an5\fs90}{\k100}Ka{\k100}ra{\kf300}o{\ko100}ke time")])
    times = [1.5, 2.5, 4.3]
    for t, picture in zip(times, ours("karaoke", times, "--sub", f)):
        compare(f"karaoke at {t} s", picture, theirs(f"karaoke{t}", t, f"ass={f}", (1280, 720)))


def case_blur():
    f = ass("blur.ass", [(1, 9, r"{\an5\pos(640,250)\frz25\fs100}Rotated"), (1, 9, r"{\an5\pos(640,500)\blur6\bord5\fs100}Blurred"),
                         (1, 9, r"{\an5\pos(1000,200)\frx45\fry30\fs80}In space")])
    compare("rotated + blurred", ours("blur", [2], "--sub", f)[0], theirs("blur", 2, f"ass={f}", (1280, 720)))


def case_overlap():
    f = ass("overlap.ass", [(1, 6, "First event, still there"), (3, 9, "Second event, above it")])
    for t, picture in zip([2, 4], ours("overlap", [2, 4], "--sub", f)):
        compare(f"overlapping events at {t} s", picture, theirs(f"overlap{t}", t, f"ass={f}", (1280, 720)))


def case_rtl():
    f = ass("rtl.ass", [(1, 9, r"{\an8}مرحبا بالعالم (123)"), (1, 9, r"{\an5}שלום עולם!"), (1, 9, "abc مرحبا def")])
    compare("right to left", ours("rtl", [2], "--sub", f)[0], theirs("rtl", 2, f"ass={f}", (1280, 720)))
    f = srt("rtl.srt", [(1, 9, "مرحبا بالعالم!\nשלום (123).")])
    compare("right to left in SRT, direction from the text", ours("rtlsrt", [2], "--sub", f, "--font", "Arial")[0],
            theirs("rtlsrt", 2, f"subtitles={f}:force_style='Encoding=-1'", (1280, 720)))
    f = srt("fallback.srt", [(1, 9, "日本語の字幕 · 한국어 · 中文\nภาษาไทย สวัสดี · हिन्दी\n😀 🎬 ✓ Ω ж")])
    picture = ours("fallback", [2], "--sub", f)[0]
    reference = theirs("fallback", 2, f"subtitles={f}:force_style='FontName=Segoe UI'", (1280, 720))
    compare("missing glyphs fall back", picture, reference, mean=12, edge=6)


def case_embedded():
    font = Path("C:/Windows/Fonts/comic.ttf").read_bytes()  # under a family name no system has
    for encoding in ("utf-16-be", "latin-1"):
        font = font.replace("Comic Sans MS".encode(encoding), "F5SubTestFont".encode(encoding))
    (WORK / "f5subtest.ttf").write_bytes(font)
    f = ass("embedded.ass", [(1, 9, r"{\an5\fs90}Embedded font: Quick 123")], font="F5SubTestFont")
    mime = ["-metadata:s:t", "mimetype=application/x-truetype-font"]
    ffmpeg("-i", f, "-attach", "f5subtest.ttf", *mime, "-c", "copy", "embedded.mkv")
    ffmpeg("-i", f, "-c", "copy", "bare.mkv")
    with_font = ours("embedded", [2], "--out", "1280x720", media="embedded.mkv")[0]
    without = ours("bare", [2], media="bare.mkv")[0]
    compare("embedded font", with_font, theirs("embedded", 2, "subtitles=embedded.mkv", (1280, 720)))
    check("embedded font is used", (np.abs(with_font.astype(int) - without.astype(int)) > 64).sum() > 2000)
    show("font attached / not attached", [("attached", with_font), ("not attached", without)])


def case_seek():
    f = ass("seek.ass", [(12, 55, r"{\an5\fs90}Began before the seek"), (41, 50, "Began after it")])
    ffmpeg("-f", "lavfi", "-i", "color=black:s=320x180:r=10:d=60", "-i", f, "-c:v", "libx264", "-g", 20, "-c:s", "copy", "seek.mkv")
    out = ["--out", "1280x720"]
    whole = ours("seek_whole", [42], *out, media="seek.mkv")[0]
    after = ours("seek_preroll", [42], *out, "--seek", 40, media="seek.mkv")[0]
    cut = ours("seek_none", [42], *out, "--seek", 40, "--preroll", 0, media="seek.mkv")[0]
    check("seek with the preroll shows the running event", np.array_equal(whole, after))
    check("seek without it does not", not np.array_equal(whole, cut))
    show("seek to 40 s, shown at 42 s", [("from the start", whole), ("seek, 30 s preroll", after), ("seek, no preroll", cut)])


def case_delay():
    f = ass("delay.ass", [(2, 4, r"{\an5\fs90}Two to four seconds")])
    plain = ours("delay0", [2.5, 5], "--sub", f)
    late = ours("delay2", [2.5, 5], "--sub", f, "--delay", 2)
    check("delay moves the event", box(plain[0]) is not None and box(plain[1]) is None and box(late[0]) is None
          and np.array_equal(late[1], plain[0]))
    show("delay +2 s", [("no delay, 2.5 s", plain[0]), ("delayed, 2.5 s", late[0]), ("delayed, 5 s", late[1])])


def case_codepage():
    line = [(1, 9, "Café déjà vu: Ærø, ñandú, œuvre, ½ € “quoted”")]
    srt("cp1252.srt", line, encoding="cp1252")
    srt("utf8.srt", line)
    a = ours("cp1252", [2], "--sub", "cp1252.srt", "--font", "Arial")[0]
    compare("external SRT, Windows-1252", a, theirs("cp1252", 2, "subtitles=cp1252.srt:charenc=CP1252", (1280, 720)))
    check("Windows-1252 = UTF-8", np.array_equal(a, ours("utf8", [2], "--sub", "utf8.srt", "--font", "Arial")[0]))
    srt("cp1251.srt", [(1, 9, "Привет, мир! Это субтитры.")], encoding="cp1251")
    srt("u1251.srt", [(1, 9, "Привет, мир! Это субтитры.")])
    a, b = (ours(n, [2], "--sub", f"{n}.srt")[0] for n in ("cp1251", "u1251"))
    check("Windows-1251 guessed", np.array_equal(a, b))


def case_srt():
    f = srt("styled.srt", [(1, 9, "Plain SRT with <i>italic</i>, <b>bold</b>\nand <font color=\"#ffcc00\">colour</font>")])
    compare("styled SRT", ours("srt", [2], "--sub", f, "--font", "Arial")[0], theirs("srt", 2, f"subtitles={f}", (1280, 720)))
    ffmpeg("-i", f, "-c:s", "mov_text", "movtext.mp4")
    ffmpeg("-i", f, "-c:s", "webvtt", "styled.vtt")
    compare("mov_text in MP4", ours("movtext", [2], "--font", "Arial", media="movtext.mp4")[0],
            theirs("movtext", 2, "subtitles=movtext.mp4", (1280, 720)))
    compare("external WebVTT", ours("vtt", [2], "--sub", "styled.vtt", "--font", "Arial")[0],
            theirs("vtt", 2, "subtitles=styled.vtt", (1280, 720)))


def case_window():
    events = [(1, 9, r"{\an7\pos(20,20)}Corner of the picture"), (1, 9, "Bottom of a 4:3 picture")]
    f = ass("four_three.ass", events, play=(640, 480))
    a = ours("window43", [2], "--sub", f, "--video", "160,0,960,720")[0]
    compare("4:3 video in a 16:9 window", a, theirs("window43", 2, f"crop=960:720:0:0,ass={f},pad=1280:720:160:0", (1280, 720)))
    film = srt("bars.srt", [(1, 9, "Subtitle of a wide film")])
    video = "0,93,1280,534"
    inside = ours("bars_off", [2], "--sub", film, "--video", video, "--nobars")[0]
    bars = ours("bars_on", [2], "--sub", film, "--video", video)[0]
    check("black bars", box(bars)[3] > 627 >= box(inside)[3], f"{box(bars)} {box(inside)}")
    big = ours("bars_big", [2], "--sub", film, "--video", video, "--size", 1.8, "--raise", 40)[0]
    check("size and position", box(big)[3] < box(inside)[1], f"{box(big)}")
    show("film 2.40:1 in 16:9", [("in the bars", bars), ("picture only", inside), ("size 1.8, raised 40%", big)])


def case_1440():
    f = ass("hd.ass", [(1, 9, r"{\an8\fs72}1080p script at 1440p"), (1, 9, r"{\an5\pos(960,540)\blur3\frz10\fs130}Sharp edges"),
                       (1, 9, r"{\fs60}The small text stays sharp: 0123456789")], play=(1920, 1080))
    ffmpeg("-f", "lavfi", "-i", "color=black:s=1920x1080:r=1:d=10", "-i", f, "-c:v", "libx264", "-preset", "ultrafast",
           "-c:s", "copy", "hd.mkv")
    a = ours("hd", [2], "--out", "2560x1440", media="hd.mkv")[0]
    # ffmpeg with the video's size as storage size, as ours
    compare("1080p script on 1440p", a, theirs("hd", 2, f"ass={f}:original_size=1920x1080", (2560, 1440)))


def bitmap_events():
    return [(1, 4, 340, 580, words(600, 100, "Picture subtitle", 48), PALETTE, False),
            (5, 8, 440, 40, words(400, 100, "Forced one", 48), PALETTE, True)]


def case_pgs():
    f = sup("plain.sup", bitmap_events())
    ffmpeg("-copyts", "-i", f, "-map", 0, "-c", "copy", "pgs.mkv")
    pictures = ours("pgs", [2, 4.5, 6], media="pgs.mkv")
    compare("PGS", pictures[0], bitmap_ref("pgs", 2, "pgs.mkv", (1280, 720)), mean=3, edge=0)
    compare("PGS, forced", pictures[2], bitmap_ref("pgs6", 6, "pgs.mkv", (1280, 720)), mean=3, edge=0)
    check("PGS cleared between", box(pictures[1]) is None)
    forced = ours("pgs_forced", [2, 6], "--forced", media="pgs.mkv")
    check("forced only", box(forced[0]) is None and np.array_equal(forced[1], pictures[2]))
    big = ours("pgs_big", [2], "--out", "2560x1440", media="pgs.mkv")[0]
    small = np.asarray(Image.fromarray(pictures[0]).resize((2560, 1440), Image.BILINEAR))
    compare("PGS at 1440p (vs bilinear of 720p)", big, small, mean=8, edge=2, label=("ours", "resized"))
    

def case_dvd():
    # ffmpeg's encoders take the picture from the PGS decoder
    sup("dvd.sup", [(1, 4, 60, 450, words(600, 100, "DVD subtitle", 48), PALETTE, False)], canvas=(720, 576))
    for codec, out in (("dvdsub", "dvd.mkv"), ("dvbsub", "dvb.mkv")):
        ffmpeg("-copyts", "-i", "dvd.sup", "-map", 0, "-c:s", codec, out)
        name = "DVD (VobSub in MKV)" if codec == "dvdsub" else "DVB"
        a = ours(codec, [2], "--out", "720x576", media=out)[0]
        compare(name, a, bitmap_ref(codec, 2, out, (720, 576)), mean=3, edge=1)
    idx = vobsub("dvd.mkv", "external", (720, 576), 1000)
    a = ours("idx", [2], "--out", "720x576", "--sub", idx)[0]
    check("a VobSub file stays after a seek", np.array_equal(a, ours("idx_seek", [2], "--out", "720x576", "--sub", idx, "--seek", 1)[0]))
    check("external .idx + .sub", np.array_equal(a, ours("dvdsub", [2], "--out", "720x576", media="dvd.mkv")[0]))
    b = ours("sub", [2], "--out", "720x576", "--sub", "external.sub")[0]
    check("the .sub names the same pair", np.array_equal(a, b))


# ---- the sheet: a row per case, its columns named, all cropped to where anything shows

def sheet(path):
    font = ImageFont.truetype("C:/Windows/Fonts/segoeui.ttf", 18)
    width, height, title, label, gap = 520, 220, 28, 24, 8
    image = Image.new("RGB", (3 * (width + gap) + gap, len(ROWS) * (title + label + height + gap) + gap), (40, 40, 48))
    draw = ImageDraw.Draw(image)
    y = gap
    for name, pictures, back in ROWS:
        boxes = [b for b in (box(p, back) for _, p in pictures[:2 if pictures[-1][0].startswith("difference") else None]) if b]
        h, w = pictures[0][1].shape[:2]
        area = (min(b[0] for b in boxes), min(b[1] for b in boxes), max(b[2] for b in boxes), max(b[3] for b in boxes))
        area = (max(area[0] - 12, 0), max(area[1] - 12, 0), min(area[2] + 12, w), min(area[3] + 12, h))
        draw.text((gap, y), name, font=font, fill=(255, 210, 90))
        y += title
        for i, (column, picture) in enumerate(pictures):
            x = gap + i * (width + gap)
            draw.text((x, y), column, font=font, fill=(210, 210, 220))
            crop = Image.fromarray(picture).crop(area)
            crop.thumbnail((width, height), Image.LANCZOS)
            image.paste((90, 90, 100), (x - 1, y + label - 1, x + width + 1, y + label + height + 1))
            image.paste((0, 0, 0), (x, y + label, x + width, y + label + height))
            image.paste(crop, (x + (width - crop.width) // 2, y + label + (height - crop.height) // 2))
        y += label + height + gap
    image.save(path)


def main():
    global FFMPEG, WORK
    FFMPEG = str(Path(sys.argv[1]).resolve())
    WORK = (Path(sys.argv[2]) if len(sys.argv) > 2 else ROOT / "build" / "subs_test_files").resolve()
    WORK.mkdir(parents=True, exist_ok=True)
    cases = {n[5:]: f for n, f in globals().items() if n.startswith("case_")}
    for name in sys.argv[3:] or cases:
        try:
            cases[name]()
        except Exception as e:  # one broken case must not hide the rest
            check(f"case {name}", False, repr(e))
    if ROWS:
        sheet(WORK / "sheet.png")
        print("sheet:", WORK / "sheet.png")
    print("subs_test.py: " + ("FAILED: " + ", ".join(FAILED) if FAILED else "ok"))
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
