"""Decode against FFmpeg's CPU decoder and colour conversion against exact maths (FFmpeg's own 10-bit conversion is
biased by more than a step), on made-up clips; then what the demuxer and decoder report, damaged and changing streams,
track changes, seeks and stopping a read. python tests/decode_test.py <ffmpeg with encoders> [pixels|media|seek]

Each case runs on the GPU decoder and on the CPU one, under the D3D12 debug layer. Streams the GPU decoder would get
wrong (lossless or 4:4:4 H.264, 4:2:2, 12-bit...) must end up on the CPU.
"""
import pathlib, random, re, socket, subprocess, sys, threading
from concurrent.futures import ProcessPoolExecutor, ThreadPoolExecutor

import numpy as np

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "out/decode_test"
BENCH = ROOT / "build/f5bench.exe"
FFMPEG = sys.argv[1]
FRAMES = 5
T709 = "-colorspace bt709 -color_primaries bt709 -color_trc bt709"
T601 = "-colorspace smpte170m -color_primaries smpte170m -color_trc smpte170m"
# name, size, pixel format, encoder, matrix, range. Options: hw: the GPU decodes it; src: the picture; site: where the
# chroma sits, in luma pixels; full: the reference keeps every pixel's chroma (4:4:4, 4:2:2 and RGB sources, smooth
# pictures); untagged: no colour tags.
BT2020 = "-colorspace bt2020nc -color_primaries bt2020"
X265 = "-c:v libx265 -x265-params log-level=error"
CASES = [
    ("h264_1080", "1920x1080", "yuv420p", f"-c:v libx264 -crf 12 -bf 3 {T709}", "bt709", "tv", {}),
    ("h264_full", "1280x720", "yuv420p", f"-c:v libx264 -crf 12 {T709} -color_range pc", "bt709", "pc", {}),
    ("h264_sd", "640x360", "yuv420p", f"-c:v libx264 -crf 12 {T601}", "smpte170m", "tv", {}),
    ("hevc_10", "1920x1080", "yuv420p10le", f"{X265} -crf 12 {T709}", "bt709", "tv", {}),
    ("av1_8", "1920x1080", "yuv420p", f"-c:v libsvtav1 -crf 12 -preset 8 {T709}", "bt709", "tv", {}),
    ("av1_10", "1280x720", "yuv420p10le", f"-c:v libsvtav1 -crf 12 -preset 8 {T709}", "bt709", "tv", {}),
    ("vp9_8", "1280x720", "yuv420p", f"-c:v libvpx-vp9 -crf 12 -b:v 0 -cpu-used 8 -row-mt 1 {T709}", "bt709", "tv", {}),
    # MPEG-2 does not fix the inverse DCT to the bit: the GPU's and FFmpeg's drift apart a little
    ("mpeg2", "1280x720", "yuv420p", f"-c:v mpeg2video -q:v 2 {T709}", "bt709", "tv", {"steps": 10}),
    # lossless H.264 is profile "High 4:4:4 Predictive" also in 4:2:0: the GPU's decoder gets it wrong
    ("h264_ll", "960x540", "yuv420p", f"-c:v libx264 -qp 0 {T709}", "bt709", "tv", {"hw": False, "src": "testsrc2"}),
    ("h264_444", "960x540", "yuv444p", f"-c:v libx264 -qp 0 {T709}", "bt709", "tv", {"hw": False, "full": True}),
    ("h264_422", "960x540", "yuv422p", f"-c:v libx264 -crf 8 {T709}", "bt709", "tv", {"hw": False, "full": True}),
    ("h264_10", "960x540", "yuv420p10le", f"-c:v libx264 -crf 12 {T709}", "bt709", "tv", {"hw": False}),
    ("hevc_ll", "960x540", "yuv420p", f"-c:v libx265 -x265-params log-level=error:lossless=1 {T709}", "bt709", "tv", {"src": "testsrc2"}),
    ("hevc_444", "960x540", "yuv444p", f"{X265} -crf 8 {T709}", "bt709", "tv", {"hw": False, "full": True}),
    ("hevc_422", "960x540", "yuv422p10le", f"{X265} -crf 8 {T709}", "bt709", "tv", {"hw": False, "full": True}),
    ("hevc_12", "960x540", "yuv420p12le", f"{X265} -crf 8 {T709}", "bt709", "tv", {"hw": False}),
    ("vp9_444", "960x540", "yuv444p", f"-c:v libvpx-vp9 -crf 8 -b:v 0 -cpu-used 8 {T709}", "bt709", "tv", {"hw": False, "full": True}),
    ("rgb", "960x540", "gbrp", "-c:v libx264rgb -qp 0", "rgb", "pc", {"hw": False, "full": True}),
    ("wide_untagged", "1280x534", "yuv420p", "-c:v libx264 -crf 12", "bt709", "tv", {"untagged": True}),
    ("full_10", "960x540", "yuv420p10le", f"{X265} -crf 12 {T709} -color_range pc", "bt709", "pc", {}),
    ("pq_2020", "960x540", "yuv420p10le", f"{X265} -crf 12 {BT2020} -color_trc smpte2084", "bt2020", "tv", {}),
    ("odd_vp9", "855x481", "yuv420p", f"-c:v libvpx-vp9 -crf 8 -b:v 0 -cpu-used 8 {T709}", "bt709", "tv", {"hw": False}),
    ("odd_ffv1", "855x481", "yuv420p", f"-c:v ffv1 {T709}", "bt709", "tv", {"hw": False}),
    ("topleft", "1280x720", "yuv420p", f"-c:v libx264 -crf 8 {T709} -chroma_sample_location topleft", "bt709", "tv",
     {"site": (0, 0), "src": "testsrc2"}),
]
KR_KB = {"bt709": (0.2126, 0.0722), "smpte170m": (0.299, 0.114), "bt2020": (0.2627, 0.0593)}


def run(args):
    r = subprocess.run(args, capture_output=True, text=True)
    if r.returncode:
        raise RuntimeError(f"{args[0]}: {r.stderr[-600:] or r.stdout[-600:]}")
    return r.stdout.strip()


def encode(out, source, filters, enc, frames=None):
    run([FFMPEG, "-v", "error", "-y", "-f", "lavfi", "-i", source, *(["-frames:v", str(frames)] if frames else []),
         "-vf", filters, *enc.split(), str(out)])


def depth(pix):
    return 12 if "12" in pix else 10 if "10" in pix else 8


def make(case):
    name, size, pix, enc, matrix, rng, options = case
    clip, ref = OUT / f"{name}.mkv", OUT / f"{name}.ref"
    smooth = f"gradients=s={size}:r=24:d=1:c0=0x203060:c1=0xE0A040:c2=0x40C080:nb_colors=3:seed=3"
    src = f"testsrc2=s={size}:r=24:d=1" if options.get("src") else smooth
    if not options.get("full"):
        src += ",noise=alls=2"
    site = ":out_chroma_loc=topleft" if options.get("site") == (0, 0) else ""
    scale = "" if matrix == "rgb" else f"scale=out_color_matrix={matrix}:out_range={rng}{site},"
    if options.get("untagged"):
        scale += "setparams=colorspace=unknown:color_primaries=unknown:color_trc=unknown,"
    # "gradients" gives RGB: go there in the asked format even for an odd size
    encode(clip, src, f"format=rgb24,{scale}format={pix}", enc, FRAMES)
    bits = min(depth(pix), 10)
    want = pix
    if matrix == "rgb":
        want = "rgb24"
    elif options.get("full"):
        want = "yuv444p10le" if bits == 10 else "yuv444p"
    elif depth(pix) == 12:
        want = "yuv420p10le"
    run([FFMPEG, "-v", "error", "-y", "-i", str(clip), "-f", "rawvideo", "-pix_fmt", want, str(ref)])
    return name


def exact(path, size, ten, matrix, rng, full, site=(0, 0.5)):
    """4:2:0, chroma sample (0, 0) at `site` in luma pixels, interpolated linearly. full: 4:4:4 (or RGB as it is)."""
    w, h = map(int, size.split("x"))
    if matrix == "rgb":
        return np.fromfile(path, np.uint8).reshape(-1, h, w, 3).astype(np.int32)
    cw, ch = (w, h) if full else ((w + 1) // 2, (h + 1) // 2)
    raw = np.fromfile(path, "<u2" if ten else np.uint8).reshape(-1, w * h + 2 * cw * ch).astype(np.float32)
    top, unit = (1023, 4) if ten else (255, 1)
    kr, kb = KR_KB[matrix]

    def axis(count, chroma, pos):
        at = (np.arange(count) - pos) / 2
        low = np.floor(at).astype(int)
        return np.clip(low, 0, chroma - 1), np.clip(low + 1, 0, chroma - 1), (at - low).astype(np.float32)

    def up(c):
        c = c.reshape(-1, ch, cw)
        if full:
            return c
        a, b, t = axis(h, ch, site[1])
        c = c[:, a] * (1 - t)[:, None] + c[:, b] * t[:, None]
        a, b, t = axis(w, cw, site[0])
        return c[..., a] * (1 - t) + c[..., b] * t

    luma = raw[:, :w * h].reshape(-1, h, w)
    cb, cr = (up(raw[:, k:k + cw * ch]) for k in (w * h, w * h + cw * ch))
    if rng == "pc":
        luma, cb, cr = luma / top, (cb - 128 * unit) / top, (cr - 128 * unit) / top
    else:
        luma, cb, cr = (luma - 16 * unit) / (219 * unit), (cb - 128 * unit) / (224 * unit), (cr - 128 * unit) / (224 * unit)
    r, b = luma + 2 * (1 - kr) * cr, luma + 2 * (1 - kb) * cb
    g = (luma - kr * r - kb * b) / (1 - kr - kb)
    return np.rint(np.clip(np.stack([r, g, b], -1), 0, 1) * top).astype(np.int32)


def rgb(path, size, ten):
    w, h = map(int, size.split("x"))
    if ten:
        v = np.fromfile(path, "<u4").reshape(-1, h, w)
        return np.stack([v & 1023, v >> 10 & 1023, v >> 20 & 1023], -1).astype(np.int32)
    return np.fromfile(path, np.uint8).reshape(-1, h, w, 4)[..., :3].astype(np.int32)


def check(case):
    name, size, pix, _, matrix, rng, options = case
    ten = depth(pix) > 8
    make(case)
    full = options.get("full", False)
    want = exact(OUT / f"{name}.ref", size, ten, matrix, rng, full, options.get("site", (0, 0.5)))
    lines, good, outputs = [], True, []
    for mode in ("gpu", "cpu"):
        raw = OUT / f"{name}.{mode}"
        line = run([str(BENCH), "decode", str(OUT / f"{name}.mkv"), str(raw), str(FRAMES), "debug", *(["cpu"] if mode == "cpu" else [])])
        got = rgb(raw, size, ten)
        d = np.abs(got - want) if got.shape == want.shape else np.array([999])
        on_gpu = mode == "gpu" and options.get("hw", True)
        # One step: the GPU's texture filter precision. Where chroma was thrown away (full) or 12 bits rounded to 10, a
        # few more; wrong pictures are hundreds off.
        steps = (16 if ten else 4) if full else 3 if depth(pix) == 12 else 1
        ok = d.max() <= (options.get("steps", steps) if on_gpu else steps) and on_gpu == ("on the GPU" in line) and "debug errors 0" in line
        outputs.append(got)
        if mode == "cpu":
            ok &= outputs[0].shape == got.shape and np.abs(outputs[0] - got).max() <= options.get("steps", 1)
        good &= ok
        lines.append(f"{'ok  ' if ok else 'FAIL'} {name:13} {mode}: mean {d.mean():.3f} max {d.max()} | {line}")
        raw.unlink()
    (OUT / f"{name}.ref").unlink()
    print("\n".join(lines), flush=True)
    return good


def bench(*args):
    """The exit code and everything printed."""
    r = subprocess.run([str(BENCH), *map(str, args)], capture_output=True, text=True, timeout=50)
    return r.returncode, r.stdout + r.stderr


def expect(what, ok, output=""):
    print(f"{'ok  ' if ok else 'FAIL'} {what}", flush=True)
    if not ok:
        print("\n".join(line for line in output.splitlines() if not line.startswith("["))[-1500:], flush=True)
    return ok


def clip(name, size, seconds, enc, filters="format=yuv420p"):
    path = OUT / name
    encode(path, f"testsrc2=s={size}:r=24:d={seconds}", filters, enc)
    return path


def damage(source, target, places=6, length=400):
    data = bytearray(source.read_bytes())
    r = random.Random(1)
    for k in range(places):
        at = len(data) * (k + 2) // (places + 3)
        data[at:at + length] = r.randbytes(length)
    target.write_bytes(data)
    return target


def media():
    good = True

    def props(name, path, *wanted, modes=("gpu", "cpu")):
        nonlocal good
        for mode in modes:
            code, out = bench("media", path, "debug", *(["cpu"] if mode == "cpu" else []))
            missing = [w for w in wanted if w not in out]
            good &= expect(f"{name} {mode}{'' if not missing else ': no ' + str(missing)}", code == 0 and not missing, out)

    plain = "-c:v libx264 -crf 20 -bf 3"
    steady = ("0 not later than the one before, 0 without duration", "debug errors 0")
    props("untagged small video is BT.601", clip("sd.mkv", "640x360", 1, plain), "kr 0.2990", *steady)
    props("HLG", clip("hlg.mkv", "640x360", 1, f"{X265} -color_trc arib-std-b67 {BT2020}", "format=yuv420p10le"),
          "transfer 18 HLG", "primaries 9", "kr 0.2627")
    props("PQ", clip("pq.mkv", "640x360", 1, f"{X265} -color_trc smpte2084 {BT2020}", "format=yuv420p10le"), "transfer 16 PQ", "primaries 9")
    props("chroma place and pixel shape", clip("sar.mkv", "640x360", 1, plain + " -chroma_sample_location topleft", "setsar=4/3,format=yuv420p"),
          "chroma 0.0 0.0", "pixel 1.3333")
    upright = clip("up.mp4", "640x360", 1, plain)
    run([FFMPEG, "-v", "error", "-y", "-display_rotation", "90", "-i", str(upright), "-c", "copy", str(OUT / "turned.mp4")])
    props("rotation", OUT / "turned.mp4", "rotation 270", *steady)
    for name, matrix in (("ycgco", 8), ("ictcp", 14)):
        path = clip(f"{name}.mkv", "640x360", 1, f"-c:v libx264 -bsf:v h264_metadata=matrix_coefficients={matrix}")
        for mode in ([], ["cpu"]):
            code, out = bench("media", path, "debug", *mode)
            good &= expect(f"{name} is refused", code != 0 and "is not supported" in out, out)

    # AV1 below the GPU decoder's smallest size: FFmpeg's AV1 decoder has no CPU path, so the CPU one gets the packets again
    tiny = clip("tiny_av1.mkv", "64x64", 2, "-c:v libaom-av1 -cpu-used 8 -g 24")
    props("AV1 the GPU cannot do", tiny, "libdav1d on the CPU, 48 pictures", *steady, modes=("gpu",))

    # A size change in the middle: two raw streams one after the other
    parts = [clip("small.h264", "320x240", 1, plain), clip("big.h264", "640x360", 1, plain)]
    (OUT / "change.h264").write_bytes(b"".join(p.read_bytes() for p in parts))
    props("size change", OUT / "change.h264", "picture 24 at", "now: 640x360", "48 pictures", *steady)
    raw = OUT / "change.raw"
    code, out = bench("decode", OUT / "change.h264", raw, "100", "debug")
    good &= expect("size change: every picture whole", code == 0 and raw.stat().st_size == 24 * 4 * (320 * 240 + 640 * 360), out)
    raw.unlink()

    # Damaged and cut-off files play on to the end
    for name, enc in (("h264", plain + " -g 24"), ("av1", "-c:v libsvtav1 -g 24 -svtav1-params log-level=0"), ("hevc", f"{X265} -g 24")):
        whole = clip(f"whole_{name}.mkv", "640x360", 4, enc)
        cut = OUT / f"cut_{name}.mkv"
        cut.write_bytes(whole.read_bytes()[:whole.stat().st_size * 2 // 3])
        for label, path, least, last in (("damaged", damage(whole, OUT / f"damaged_{name}.mkv"), 48, 3.5), ("cut off", cut, 30, 1.5)):
            for mode in ([], ["cpu"]):
                code, out = bench("media", path, "debug", *mode)
                m = re.search(r"(\d+) pictures, [\d.]+ to ([\d.]+) s.*?(\d+) damaged", out)
                ok = code == 0 and m and int(m[1]) >= least and float(m[2]) >= last
                good &= expect(f"{label} {name} {mode or ['gpu']}: {f'{m[1]} pictures, to {m[2]} s, {m[3]} damaged' if m else 'no summary'}", ok, out)

    # Tracks, chapters, attachments; each sound and subtitle track can be chosen
    (OUT / "s.srt").write_text("1\n00:00:00,500 --> 00:00:01,500\nhello\n")
    (OUT / "font.ttf").write_bytes(bytes(range(256)))
    (OUT / "chapters.txt").write_text(";FFMETADATA1\n[CHAPTER]\nTIMEBASE=1/1000\nSTART=0\nEND=1000\ntitle=One\n"
                                      "[CHAPTER]\nTIMEBASE=1/1000\nSTART=1000\nEND=2000\ntitle=Two\n")
    srt = str(OUT / "s.srt")
    video = clip("plain.mkv", "640x360", 2, plain)
    run([FFMPEG, "-v", "error", "-y", "-i", str(video), "-f", "lavfi", "-i", "sine=d=2", "-i", srt, "-i", srt, "-i", str(OUT / "chapters.txt"),
         "-map", "0:v", "-map", "1:a", "-map", "1:a", "-map", "2", "-map", "3", "-map_metadata", "4", "-map_chapters", "4",
         "-c:v", "copy", "-c:a", "aac", "-c:s:0", "srt", "-c:s:1", "ass",
         "-metadata:s:a:0", "language=eng", "-metadata:s:a:1", "language=jpn", "-metadata:s:a:1", "title=Original",
         "-metadata:s:s:0", "language=eng", "-metadata:s:s:1", "language=jpn",
         "-disposition:a:0", "0", "-disposition:a:1", "default", "-disposition:s:0", "0", "-disposition:s:1", "forced",
         "-attach", str(OUT / "font.ttf"), "-metadata:s:t", "mimetype=application/x-truetype-font", "-metadata:s:t", "filename=font.ttf", str(OUT / "tracks.mkv")])
    props("tracks", OUT / "tracks.mkv", "duration 2.0", "video h264, language '', title ''",
          "audio aac, language 'eng', title ''\n", "audio aac, language 'jpn', title 'Original', default, chosen",
          "subtitle subrip, language 'eng', title ''\n", "subtitle ass, language 'jpn', title '', forced, chosen",
          "attachment ttf, language '', title 'font.ttf'", "chapter 0.000 - 1.000 'One'", "chapter 1.000 - 2.000 'Two'",
          "track 1 chosen: packets come", "track 2 chosen: packets come", "track 3 chosen: packets come", "track 4 chosen: packets come",
          modes=("gpu",))
    return good


def seeks():
    """100 random seeks, the ends, and playing on: the same picture as reading from the start, within half a frame."""
    x264 = "-c:v libx264 -crf 20 -bf 5"
    base = clip("seek.mkv", "640x360", 6, x264 + " -g 48")
    for name in ("seek.mp4", "seek.ts"):
        run([FFMPEG, "-v", "error", "-y", "-i", str(base), "-c", "copy", str(OUT / name)])
    mpeg2 = "-c:v mpeg2video -g 24 -bf 2 -q:v 3"  # open GOPs
    clips = [base, OUT / "seek.mp4", OUT / "seek.ts",
             clip("open_h264.mkv", "640x360", 6, x264 + " -x264-params open-gop=1:keyint=36:b-pyramid=normal"),
             clip("open_hevc.mkv", "640x360", 6, f"{X265}:keyint=36:open-gop=1", "format=yuv420p10le"),
             clip("open_mpeg2.ts", "640x360", 6, mpeg2), clip("open_mpeg2.mpg", "640x360", 6, mpeg2),
             clip("av1.mkv", "640x360", 6, "-c:v libsvtav1 -g 48 -svtav1-params log-level=0"),
             clip("vp9.webm", "640x360", 6, "-c:v libvpx-vp9 -g 48 -cpu-used 8"),
             clip("tiny_seek.mkv", "64x64", 3, "-c:v libaom-av1 -cpu-used 8 -g 24")]

    def one(job):
        path, mode = job
        code, out = bench("seek", path, "100", "debug", *mode)
        summary = next((line for line in out.splitlines() if line.startswith(("ok:", "FAIL:", "error:"))), "no summary")
        return expect(f"seek {path.name:15} {(mode or ['gpu'])[0]}: {summary}", code == 0, out)

    with ThreadPoolExecutor(4) as pool:
        return all(list(pool.map(one, [(c, m) for c in clips for m in ([], ["cpu"])])))


def stops():
    """A server that stops sending: before anything, and in the middle of the video."""
    path = clip("stall.ts", "640x360", 6, "-c:v libx264 -crf 20")
    good = True
    for label, share in (("while opening", 0.0), ("while reading", 0.6)):
        server = socket.create_server(("127.0.0.1", 0))
        done = threading.Event()

        def serve():
            connection, _ = server.accept()
            with connection:
                data = path.read_bytes()
                connection.sendall(data[:int(len(data) * share)])
                done.wait(30)

        thread = threading.Thread(target=serve, daemon=True)
        thread.start()
        code, out = bench("stop", f"tcp://127.0.0.1:{server.getsockname()[1]}")
        done.set()
        server.close()
        good &= expect(f"stop {label}: {out.strip().splitlines()[-1]}", code == 0 and ("after 0 packets" in out) == (share == 0), out)
    return good


if __name__ == "__main__":
    OUT.mkdir(parents=True, exist_ok=True)
    parts = sys.argv[2:] or ["pixels", "media", "seek"]
    good = True
    if "pixels" in parts:
        with ProcessPoolExecutor(4) as pool:
            good &= all(list(pool.map(check, CASES)))
    if "media" in parts:
        good &= media()
        good &= stops()
    if "seek" in parts:
        good &= seeks()
    sys.exit(0 if good else 1)
