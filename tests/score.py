"""Scores a generator on real clips: every N-th picture goes in, the pictures left out are the truth.

  python tests/score.py <maker> [--every 2] [--pairs 12] [--clips a,b] [--sheet out.png] [-- bench options]
Against a plain blend of the two neighbours, on the whole picture and where it moves (the blend is off by more than 6 of 255
there or the neighbours differ by more than 12). Only 8-bit clips, only those whose frame rate leaves a real picture in between.
"""
import argparse, json, os, pathlib, re, subprocess, sys

import numpy as np

ROOT = pathlib.Path(__file__).resolve().parent.parent
BENCH = ROOT / "build/f5bench.exe"
OUT = ROOT / "out/score"
CLIPS = pathlib.Path(os.environ.get("F5BENCH_CLIPS", ROOT / "clips"))


def bench(*args):
    r = subprocess.run([str(BENCH), *map(str, args)], capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"f5bench {' '.join(map(str, args))}: {r.stdout}{r.stderr}")
    return r.stdout


def psnr(a, b, mask=None):
    d = (a.astype(np.float32) - b) ** 2
    d = d.mean(-1)
    return 10 * np.log10(255 ** 2 / max(float(d[mask].mean() if mask is not None else d.mean()), 1e-9))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("maker")
    ap.add_argument("--every", type=int, default=2)
    ap.add_argument("--pairs", type=int, default=12)
    ap.add_argument("--clips")
    ap.add_argument("--keep", help="folder for the worst picture of each clip, as .npz (truth, made, blend, before, after)")
    ap.add_argument("options", nargs="*")
    a = ap.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    clips = json.loads((ROOT / "tools/clips.json").read_text())
    names = a.clips.split(",") if a.clips else [n for n, c in clips.items() if c["fps"] >= 50]
    n, bad = a.every, 0
    print(f"{a.maker}, every {n}. picture of 1, {n - 1} made per pair; dB against the real pictures, higher is better")
    for name in names:
        clip = CLIPS / f"{name}.mkv"
        real, made = OUT / f"{name}.real", OUT / f"{name}.{a.maker}"
        size = re.search(r"(\d+)x(\d+)", bench("decode", clip, real, a.pairs * n + 1))
        log = bench("gen", clip, made, a.maker, n - 1, f"every={n}", f"pairs={a.pairs}", *a.options)
        w, h = int(size[1]), int(size[2])
        truth = np.fromfile(real, np.uint8).reshape(-1, h, w, 4)[..., :3]
        got = np.fromfile(made, np.uint8).reshape(-1, h, w, 4)[..., :3]
        rows, black, still = [], 0, 0
        for i in range(len(got)):
            pair, k = divmod(i, n - 1)
            before, after, want = (truth[pair * n + j].astype(np.float32) for j in (0, n, k + 1))
            t = (k + 1) / n
            blend = before * (1 - t) + after * t
            moving = np.abs(after - before).max(-1) > 12
            if not got[i].any() and want.any():  # nothing was written: right only at a cut, and counted against those
                black += 1
                continue
            if moving.mean() < 0.001:  # nothing moves: nothing to judge
                still += 1
                continue
            rows.append((psnr(got[i], want), psnr(blend, want), psnr(got[i], want, moving), psnr(blend, want, moving), i, moving.mean()))
        cuts = int(re.search(r"(\d+) pictures black at cuts", log)[1])
        if black > cuts or not rows:
            print(f"FAIL {name:10} {black} black pictures ({cuts} at cuts), {len(rows)} of {len(got)} measured")
            bad += 1
            real.unlink()
            made.unlink()
            continue
        r = np.array(rows)
        mean = r.mean(0)
        ok = mean[2] > mean[3]
        bad += not ok
        ms = re.search(r"motion ([\d.]+) ms, generation ([\d.]+) ms.*?(\d+) resets", log)
        print(f"{'ok  ' if ok else 'FAIL'} {name:10} {clips[name]['type']:13} whole {mean[0]:5.2f} (blend {mean[1]:5.2f})  moving {mean[2]:5.2f} (blend {mean[3]:5.2f}, "
              f"worst {r[:, 2].min():5.2f})  moving area {mean[5]:4.0%}  motion {ms[1]} + generation {ms[2]} ms, resets {ms[3]}, {len(r)} pictures, {black} black at cuts, {still} still")
        if a.keep:
            i = int(r[np.argmin(r[:, 2]), 4])
            pair, k = divmod(i, n - 1)
            t = (k + 1) / n
            before, after = truth[pair * n], truth[pair * n + n]
            pathlib.Path(a.keep).mkdir(parents=True, exist_ok=True)
            np.savez(pathlib.Path(a.keep) / f"{name}_{a.maker}_{n}.npz", truth=truth[pair * n + k + 1], made=got[i], before=before, after=after,
                     blend=np.rint(before * (1 - t) + after * t).astype(np.uint8), frame=pair * n + k + 1)
        # raw frames are large: gone as soon as they are scored
        real.unlink()
        made.unlink()
    sys.exit(1 if bad else 0)


main()
