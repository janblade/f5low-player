# HDR pictures in the SDR window, against numpy; SDR pictures against another build's. A test window, muted.
#   python tests/player_hdr.py <ffmpeg.exe> <work folder> [an earlier f5player.exe for the SDR comparison]
# GPU: run through tools/gpulock.sh.
import os, shutil, subprocess, sys

import numpy as np

os.environ.setdefault("F5P_EXE", os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "build", "f5player.exe"))
import player_run  # noqa: E402
from player_run import SHOT, Player, check, png  # noqa: E402

# R'G'B' signals of 8 patches, 4 x 2: black, grey of about 100 and 203 nits (PQ), bright, clipping white, three colours
PATCHES = np.array([(0, 0, 0), (0.508, 0.508, 0.508), (0.5807, 0.5807, 0.5807), (0.752, 0.752, 0.752),
                    (1, 1, 1), (0.58, 0.25, 0.2), (0.3, 0.6, 0.3), (0.25, 0.3, 0.68)])
TOLERANCE = {"pq": 3, "hlg": 4}  # 8-bit levels: 10-bit YUV, the player's 10-bit (PQ) or 8-bit (HLG) RGB, the GPU's pow
TAGS = {"pq": ("bt2020", "smpte2084", "bt2020nc"), "hlg": ("bt2020", "arib-std-b67", "bt2020nc"), "sdr": ("bt709", "bt709", "bt709")}
LUMA = {"bt2020nc": (0.2627, 0.0593), "bt709": (0.2126, 0.0722)}


def yuv(kind):
    """the patches as 10-bit limited-range Y, Cb, Cr codes"""
    kr, kb = LUMA[TAGS[kind][2]]
    y = PATCHES @ [kr, 1 - kr - kb, kb]
    cb, cr = (PATCHES[:, 2] - y) / (2 * (1 - kb)), (PATCHES[:, 0] - y) / (2 * (1 - kr))
    return np.round(64 + 876 * y), np.round(512 + 896 * cb), np.round(512 + 896 * cr)


def clip(ffmpeg, work, kind, width, height):
    out = os.path.join(work, "%s-%d.mkv" % (kind, height))
    planes = []
    for n, code in enumerate(yuv(kind)):
        w, h = (width, height) if n == 0 else (width // 2, height // 2)
        grid = code.reshape(2, 4)
        planes.append(np.repeat(np.repeat(grid, h // 2, 0), w // 4, 1).astype("<u2").tobytes())
    primaries, transfer, matrix = TAGS[kind]
    subprocess.run([ffmpeg, "-y", "-hide_banner", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "yuv420p10le",
                    "-s", "%dx%d" % (width, height), "-r", "24", "-i", "-", "-vf",
                    "loop=-1:1,setparams=range=tv:color_primaries=%s:color_trc=%s:colorspace=%s" % (primaries, transfer, matrix),
                    "-t", "30", "-c:v", "ffv1", out], input=b"".join(planes), check=True)
    return out


def expected(kind):
    """what the window should show, 8-bit"""
    kr, kb = LUMA[TAGS[kind][2]]
    y, cb, cr = yuv(kind)
    y, cb, cr = (y - 64) / 876, (cb - 512) / 896, (cr - 512) / 896
    r, b = y + 2 * (1 - kr) * cr, y + 2 * (1 - kb) * cb
    e = np.clip(np.stack([r, (y - kr * r - kb * b) / (1 - kr - kb), b], 1), 0, 1)
    if kind == "pq":
        p = e ** (1 / 78.84375)
        c = (np.maximum(p - 0.8359375, 0) / (18.8515625 - 18.6875 * p)) ** (1 / 0.1593017578125) * 10000 / 203
    else:
        scene = np.where(e <= 0.5, e * e / 3, (np.exp((e - 0.55991073) / 0.17883277) + 0.28466892) / 12)
        c = scene * np.maximum(scene @ [0.2627, 0.678, 0.0593], 1e-6)[:, None] ** 0.2 * 1000 / 203
    to709 = np.array([(1.6605, -0.5876, -0.0728), (-0.1246, 1.1329, -0.0083), (-0.0182, -0.1006, 1.1187)])
    c = np.maximum(c @ to709.T, 0)
    peak = c.max(1, keepdims=True)
    c = np.where(peak > 0.75, c * (0.75 + 0.25 * (peak - 0.75) / np.maximum(peak - 0.5, 0.25)) / np.maximum(peak, 1e-9), c)
    return np.round(255 * np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055))


def show(work, name, film):
    """the window's picture once the controls have gone"""
    data = os.path.join(work, "data")
    shutil.rmtree(data, ignore_errors=True)
    os.makedirs(data)
    open(os.path.join(data, "settings.txt"), "w", newline="\n").write("F5Low settings 1\nmuted=1\n")
    p = Player(work, name, ["--debug-layer", film])
    p.size(1280, 720)
    p.wait(6)
    p.post(SHOT, then=0.6)
    log = p.close()
    check("debug errors 0" in log.summary and not log.has("fatal"), "no D3D12 debug errors, no failure")
    raw = os.path.join(p.shots, "shot0.rgba")
    head, pixels = open(raw, "rb").read().split(b"\n", 1)
    width, height = map(int, head.split())
    png(raw, os.path.join(work, name + ".png"))
    return np.frombuffer(pixels, np.uint8).reshape(height, width, 4)[:, :, :3].astype(int)


def patches(picture):
    """the middle of each patch of a 16:9 film letterboxed into the window"""
    height, width = picture.shape[:2]
    w = min(width, height * 16 / 9)
    h = w * 9 / 16
    at = [(int((height - h) / 2 + h * (0.25 + 0.5 * (k // 4))), int((width - w) / 2 + w * (0.125 + 0.25 * (k % 4)))) for k in range(8)]
    return np.array([picture[y - 4:y + 5, x - 4:x + 5].reshape(-1, 3).mean(0) for y, x in at])


if __name__ == "__main__":
    ffmpeg, work = sys.argv[1], os.path.abspath(sys.argv[2])
    os.makedirs(work, exist_ok=True)
    if len(sys.argv) > 3:  # SDR: the same pixels as before
        film = clip(ffmpeg, work, "sdr", 1280, 720)
        after = show(work, "sdr-after", film)
        player_run.EXE = os.path.abspath(sys.argv[3])
        before = show(work, "sdr-before", film)
        different = int((before != after).any(2).sum()) if before.shape == after.shape else -1
        check(different == 0, "SDR: %d pixels differ from the earlier build (%dx%d)" % (different, after.shape[1], after.shape[0]))
    else:
        for kind, width, height in (("pq", 1280, 720), ("pq", 640, 360), ("hlg", 1280, 720)):
            got = patches(show(work, "%s-%d" % (kind, height), clip(ffmpeg, work, kind, width, height)))
            want = expected(kind)
            off = np.abs(got - want).max()
            print("  want " + " ".join("%d,%d,%d" % tuple(v) for v in want))
            print("  got  " + " ".join("%d,%d,%d" % tuple(v) for v in np.round(got)))
            check(off <= TOLERANCE[kind], "%s %dx%d: at most %.1f levels from the reference (allowed %d)" %
                  (kind, width, height, off, TOLERANCE[kind]))
    sys.exit(check.failed != 0)
