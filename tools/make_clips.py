"""Makes the short test clips of clips.json in clips/ (never committed). python tools/make_clips.py <ffmpeg with x264>"""
import json, pathlib, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

ROOT = pathlib.Path(__file__).resolve().parent.parent
FFMPEG = sys.argv[1]
# good enough to be the truth: visually lossless, still 8-bit 4:2:0 so that the GPU decodes it
ENCODE = "-an -c:v libx264 -preset medium -crf 6 -pix_fmt yuv420p -colorspace bt709 -color_primaries bt709 -color_trc bt709 -color_range tv".split()


def ranged(url, first, last):
    # curl (part of Windows) checks certificates with Windows' store; Python's own check stumbles over an expired one there
    r = subprocess.run(["curl.exe", "-sSf", "--proto", "=https", "-r", f"{first}-{last}", url], capture_output=True, timeout=400)
    if r.returncode or len(r.stdout) != last - first + 1:
        raise RuntimeError(f"{url}: download failed {r.stderr.decode(errors='replace')[-200:]}")
    return r.stdout


def make(item):
    name, c = item
    out = ROOT / "clips" / f"{name}.mkv"
    if out.exists():
        return f"{name}: already there"
    part = out.with_suffix(".part.mkv")
    if "y4m" in c:  # uncompressed: fetch only the frames wanted
        head = ranged(c["y4m"], 0, 511).split(b"\n", 1)[0] + b"\n"
        w, h = (int(next(t[1:] for t in head.decode().split() if t[0] == k)) for k in "WH")
        frame = len(b"FRAME\n") + w * h * 3 // 2
        start = len(head) + c["first"] * frame
        data = head + ranged(c["y4m"], start, start + c["frames"] * frame - 1)
        if data[len(head):len(head) + 6] != b"FRAME\n":
            raise RuntimeError(f"{name}: not at a frame start")
        cmd, feed = [FFMPEG, "-v", "error", "-y", "-i", "-", *ENCODE, str(part)], data
    else:
        cmd, feed = [FFMPEG, "-v", "error", "-y", "-ss", str(c["at"]), "-i", c["url"], "-frames:v", str(c["frames"]), *ENCODE, str(part)], None
    r = subprocess.run(cmd, input=feed, capture_output=True, timeout=400)
    if r.returncode:
        raise RuntimeError(f"{name}: {r.stderr.decode(errors='replace')[-400:]}")
    part.replace(out)
    return f"{name}: {out.stat().st_size >> 20} MB"


def attempt(item):
    try:
        return True, make(item)
    except Exception as e:
        return False, f"{item[0]}: FAILED {e}"


(ROOT / "clips").mkdir(exist_ok=True)
with ThreadPoolExecutor(4) as pool:
    results = list(pool.map(attempt, json.loads((ROOT / "tools/clips.json").read_text()).items()))
print("\n".join(text for _, text in results))
sys.exit(0 if all(ok for ok, _ in results) else 1)
