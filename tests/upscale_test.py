"""The upscale bench command against known answers, on made-up clips, under the debug layers.
python tests/upscale_test.py <an ffmpeg.exe> [folder of nvngx_dlss.dll]      (without the folder DLSS is left out)

plain at the clip's own size gives the decoded picture; flat grey stays the same grey (AI: within 1); an enlarged picture is not
shifted; the sharpeners change it; whether RTX Video did anything is reported (it is up to the driver); DLSS does better with Optical F5Low's motion as it is than with none or with the opposite sign.
"""
import pathlib, subprocess, sys

import numpy as np

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "out/upscale_test"
BENCH = ROOT / "build/f5bench.exe"
FFMPEG = sys.argv[1]
DLSS = sys.argv[2] if len(sys.argv) > 2 else None
LOSSLESS = "-c:v ffv1 -pix_fmt yuv420p -colorspace bt709 -color_primaries bt709 -color_trc bt709 -color_range tv".split()
TV = "scale=out_color_matrix=bt709:out_range=tv"


def run(args):
    r = subprocess.run([str(a) for a in args], capture_output=True, text=True)
    if r.returncode:
        raise RuntimeError(f"{args[0]}: {r.stderr[-600:] or r.stdout[-600:]}")
    return r.stdout


def clip(name, source, filters, frames):
    out = OUT / f"{name}.mkv"
    run([FFMPEG, "-v", "error", "-y", *source, "-frames:v", frames, "-vf", filters, *LOSSLESS, out])
    return out


def bench(args, width, height):
    out = OUT / "out.rgba"
    global log
    log = run([BENCH, *args[:2], out, *args[2:], "debug"])  # exit code 1 on a debug layer error
    return np.fromfile(out, np.uint8).reshape(-1, height, width, 4)[..., :3].astype(np.float64)


def upscale(path, method, width, height, *options):
    if method == "dlss":
        options = (*options, f"dlss={DLSS}")
    return bench(["upscale", path, method, width, height, *options], width, height)


def luma(a):
    return a @ np.array([0.2126, 0.7152, 0.0722])


def shift(out, ref):
    """How far, in pixels, out sits right of / below ref (least squares on ref's gradient)."""
    gy, gx = np.gradient(ref)
    s = slice(8, -8)
    gx, gy, d = gx[s, s], gy[s, s], (out - ref)[s, s]
    a = [[(gx * gx).sum(), (gx * gy).sum()], [(gx * gy).sum(), (gy * gy).sum()]]
    return np.linalg.solve(a, [-(gx * d).sum(), -(gy * d).sum()])


def check(name, ok, detail):
    print(f"{'ok  ' if ok else 'FAIL'} {name}: {detail}")
    return ok


OUT.mkdir(parents=True, exist_ok=True)
methods = ["plain", "baba", "opti", "ai", "rtx"] + (["dlss"] if DLSS else [])
# blocks of noise with soft edges: the picture, its 2x area shrink, and the same moving 1.5 / 0.5 small pixels a picture
noise = ["-f", "lavfi", "-i", "color=c=gray:s=200x120:r=25,format=gray,noise=alls=100:allf=u:all_seed=5"]
still = OUT / "still.png"
run([FFMPEG, "-v", "error", "-y", *noise, "-frames:v", 1, "-vf", "scale=1600:960:flags=bicubic", still])
loop = ["-loop", 1, "-i", still]
big = clip("big", loop, f"crop=640:360:100:100,{TV}", 3)
small = clip("small", ["-i", big], "scale=320:180:flags=area", 3)
pan = clip("pan", loop, f"crop=640:360:100+3*n:100+n:exact=1,{TV}", 36)
pan_small = clip("pan_small", ["-i", pan], "scale=320:180:flags=area", 36)
grey = clip("grey", ["-f", "lavfi", "-i", "color=c=0x808080:s=320x180:r=25"], "null", 3)

results = []
truth = bench(["decode", big], 640, 360)
same = upscale(big, "plain", 640, 360)
results.append(check("same size", np.array_equal(same, truth), f"largest difference {np.abs(same - truth).max():.0f}"))
flat = bench(["decode", grey], 320, 180)[0, 0, 0]
for m in methods:
    got = upscale(grey, m, 640, 360)
    results.append(check(f"flat grey, {m}", np.abs(got - flat).max() <= (m == "ai"), f"largest difference {np.abs(got - flat).max():.0f}"))
enlarged = {}
for m in methods:
    enlarged[m] = upscale(small, m, 640, 360)[-1]
    if m == "rtx":
        print(f"info rtx: {'NOT ACTIVE, the driver ignored it' if 'NO DIFFERENCE' in log else 'active'}")
    s = shift(luma(enlarged[m]), luma(truth[-1]))
    # a half-pixel mistake would read 0.5; DLSS, without jitter, sits about 0.1 off on this noise
    results.append(check(f"position, {m}", np.abs(s).max() < 0.25, f"shift {s[0]:+.3f} {s[1]:+.3f} px"))
for size in ((480, 270), (640, 300)):  # AI upscale makes it twice as large, and then this size
    a, b = (luma(upscale(small, m, *size)[-1]) for m in ("ai", "plain"))
    s = shift(a, b)
    results.append(check(f"position, ai at {size[0]}x{size[1]}", np.abs(s).max() < 0.1, f"shift from plain {s[0]:+.3f} {s[1]:+.3f} px"))
for m in ("baba", "opti"):
    change = np.abs(enlarged[m] - enlarged["plain"]).mean()
    # one that does nothing gives exactly 0; OptiSharpen on this noise about 0.25
    results.append(check(f"sharpens, {m}", change > 0.05, f"mean difference from plain {change:.2f} of 255"))
if DLSS:
    moving = luma(bench(["decode", pan], 640, 360)[20:36])
    db = {}
    for scale in (1, 0, -1):
        got = luma(upscale(pan_small, "dlss", 640, 360, "start=20", "frames=16", f"mvscale={scale}"))
        db[scale] = 10 * np.log10(255**2 / ((got - moving) ** 2).mean())
    results.append(check("motion convention", db[1] > max(db[0], db[-1]) + 0.5,
                         f"PSNR {db[1]:.2f} dB with the motion, {db[0]:.2f} with none, {db[-1]:.2f} reversed"))
print(f"{sum(results)} of {len(results)} passed")
sys.exit(0 if all(results) else 1)
