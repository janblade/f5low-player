"""How the numbers in src/upscale/AiNetwork.h were made. Nobody needs this to build or use the player.
   python tools/train_ai_upscale.py <ffmpeg.exe> <work folder>     (PyTorch, an NVIDIA card with 8 GB, 3 GB of disk, about half an hour)
The design is ArtCNN C4F8 (Artoriuz, MIT), and training starts from its author's last released numbers. Those know clean
pictures only; ours are for compressed video: pictures of open movies are made half as large, put through a video
encoder, and the network learns to give back the clean one. Only the brightness counts."""
import concurrent.futures, copy, glob, os, pathlib, random, re, subprocess, sys

import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F

FFMPEG, WORK = sys.argv[1], pathlib.Path(sys.argv[2]).resolve()
OUT = pathlib.Path(__file__).resolve().parent.parent / "src/upscale/AiNetwork.h"
RELEASED = "https://raw.githubusercontent.com/Artoriuz/ArtCNN/3e40fe342f082859c438488ae67ecaeec8abc0d7/GLSL/ArtCNN_C4F8.glsl"
# (c) Blender Foundation, CC BY 3.0: mango.blender.org, durian.blender.org, peach.blender.org
MOVIES = {"tos": "tearsofsteel/tearsofsteel-1080-png", "sintel": "sintel/sintel-1080-png", "bbb": "BBB/BBB-1080-png"}
# Drawn by hand: Sita Sings the Blues by Nina Paley, public domain (CC0). Stored as 1440x1080 and used as it is stored
SITA = "https://archive.org/download/Sita_Sings_the_Blues/SSTB_1080_FINAL_2009_02.mov"


def curl(url, to=None):
    if to and to.exists():
        return
    r = subprocess.run(["curl", "-sf", "--max-time", "120", *(["-o", f"{to}.part"] if to else []), url], capture_output=True)
    if r.returncode:
        raise RuntimeError(f"{url} did not come: run this again to go on")
    if to:
        os.replace(f"{to}.part", to)
    return r.stdout.decode()


def fetch():
    """Some 30 places of 8 pictures in a row from each movie, none from its last tenth."""
    random.seed(7)
    jobs = []
    for tag, folder in MOVIES.items():
        names = re.findall(r'href="([^"?/]+\.png)"', curl(f"https://media.xiph.org/{folder}/"))
        first, last = int(len(names) * .02), int(len(names) * .88)
        for spot in range(30):
            at = first + (last - first) * spot // 30 + random.randrange(40)
            to = WORK / f"clean/{tag}_{spot:02}"
            to.mkdir(parents=True, exist_ok=True)
            jobs += [(f"https://media.xiph.org/{folder}/{names[at + k]}", to / f"{k}.png") for k in range(8)]
    with concurrent.futures.ThreadPoolExecutor(4) as pool: # not more: somebody else's server
        list(pool.map(lambda j: curl(*j), jobs))
        list(pool.map(sita, range(36)))


def sita(spot):
    to = WORK / f"clean/sita_{spot:02}"
    to.mkdir(parents=True, exist_ok=True)
    if len(list(to.iterdir())) < 8:
        ffmpeg("-ss", 300 + 113 * spot, "-i", SITA, "-frames:v", 8, "-start_number", 0, to / "%d.png")


def ffmpeg(*args):
    return subprocess.run([FFMPEG, "-v", "error", "-y", "-threads", "2", *map(str, args)], capture_output=True, check=True).stdout


def brightness(clip, width, height):
    raw = ffmpeg("-i", clip, "-vf", "extractplanes=y", "-pix_fmt", "gray", "-f", "rawvideo", "-")
    return np.frombuffer(raw, np.uint8).reshape(-1, height, width)


def pair(job):
    """The clean pictures, and four versions at half the size, each by another encoder and strength."""
    name, source = job
    out, rnd = WORK / f"pairs/{name}.npz", random.Random(name)
    if out.exists():
        return
    clean = WORK / f"pairs/{name}.mkv"
    ffmpeg(*source, "-frames:v", 8, "-vf", "crop=iw-mod(iw\\,4):ih-mod(ih\\,4),scale=out_color_matrix=bt709:out_range=tv:flags=accurate_rnd+full_chroma_int,format=yuv420p", "-c:v", "ffv1", clean)
    probe = subprocess.run([FFMPEG, "-i", clean], capture_output=True, text=True).stderr
    width, height = map(int, re.search(r"Video:.*?, (\d+)x(\d+)", probe).groups())
    small = []
    for k in range(4):
        curve = rnd.choice(["lanczos", "bicubic", "area", "bicublin"])
        codec = rnd.choice([("ffv1",), ("libx264", "-crf", rnd.randint(16, 23), "-preset", "medium"),
                            ("libx264", "-crf", rnd.randint(20, 30), "-preset", "fast"), ("libx264", "-crf", rnd.randint(20, 28)),
                            ("libvpx-vp9", "-crf", rnd.randint(26, 40), "-b:v", "0", "-cpu-used", "4"),
                            ("libx265", "-crf", rnd.randint(20, 30), "-x265-params", "log-level=none:pools=2")])
        low = WORK / f"pairs/{name}_{k}.mkv"
        ffmpeg("-i", clean, "-vf", f"scale={width // 2}:{height // 2}:flags={curve}", "-c:v", *codec, low)
        small.append(brightness(low, width // 2, height // 2))
        low.unlink()
    pictures = brightness(clean, width, height)
    clean.unlink()
    use = [0, 3, 6]
    np.savez(out.with_suffix(".part.npz"), clean=pictures[use], small=np.stack([s[use] for s in small]))
    os.replace(out.with_suffix(".part.npz"), out)


def pairs():
    (WORK / "pairs").mkdir(exist_ok=True)
    jobs = [(p.name, ("-framerate", 24, "-i", p / "%d.png"))
            for p in sorted((WORK / "clean").iterdir()) if len(list(p.glob("*.png"))) == 8]
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        list(pool.map(pair, jobs))


class Network(nn.Module):
    def __init__(self):
        super().__init__()
        layer = lambda i, o: nn.Conv2d(i, o, 3, padding=1, padding_mode="replicate")
        self.c = nn.ModuleList([layer(1, 8), *(layer(8, 8) for _ in range(5)), layer(8, 4)])

    def forward(self, x):
        first = y = self.c[0](x)
        for c in self.c[1:5]:
            y = F.relu(c(y))
        return F.pixel_shuffle(self.c[6](self.c[5](y) + first), 2)

    @torch.no_grad()
    def released(self):
        """The numbers out of the author's shader: one vec4 or mat4 for each place read, four features at a time."""
        numbers = lambda s: torch.tensor([float(v) for v in re.findall(r"-?\d+\.?\d*(?:e-?\d+)?", s)])
        passes = curl(RELEASED).split("//!DESC")[1:14]
        assert len(passes) == 13
        for k, text in enumerate(passes):
            c, o = self.c[k // 2], k % 2 * 4
            c.bias[o:o + 4] = numbers(re.search(r"result = vec4\((.*?)\)", text)[1])
            found = re.findall(r"result \+= (?:mat4|vec4)\((.*?)\) \* \(?(\w+?)_texOff\(vec2\((-?\d), (-?\d)\)\)", text)
            read = sorted({f[1] for f in found})
            for values, name, x, y in found:
                v, i = numbers(values), read.index(name) * 4
                c.weight[o:o + 4, i:i + len(v) // 4, int(y) + 1, int(x) + 1] = v.view(-1, 4).T
        return self


def train(net, steps=60000, batch=48, side=72):
    torch.manual_seed(1)
    torch.backends.cudnn.benchmark = True
    clean, small = [], []
    for file in sorted(glob.glob(str(WORK / "pairs/*_??.npz"))):
        d = np.load(file)
        for i in range(len(d["clean"])):
            for version in d["small"]:
                clean.append(torch.from_numpy(d["clean"][i]).cuda())
                small.append(torch.from_numpy(version[i]).cuda())
    unit = lambda v: ((torch.stack(v)[:, None].float() - 16) / 219).clamp(0, 1)
    net = net.cuda()
    mean = copy.deepcopy(net) # a running mean of the numbers: steadier than the last ones
    adam, rnd = torch.optim.Adam(net.parameters()), np.random.default_rng(1)
    for step in range(steps):
        x, y = [], []
        for i in rnd.integers(0, len(clean), batch):
            h, w = small[i].shape
            a, b, turn = rnd.integers(0, h - side), rnd.integers(0, w - side), rnd.integers(0, 8)
            p, q = small[i][a:a + side, b:b + side], clean[i][2 * a:2 * (a + side), 2 * b:2 * (b + side)]
            if turn & 1: p, q = p.flip(0), q.flip(0)
            if turn & 2: p, q = p.flip(1), q.flip(1)
            if turn & 4: p, q = p.T, q.T
            x.append(p)
            y.append(q)
        off = (net(unit(x)) - unit(y))[..., 8:-8, 8:-8]
        for group in adam.param_groups:
            group["lr"] = max(1e-5, .5e-3 * (1 + np.cos(np.pi * step / steps))) * min(1, (step + 1) / 500)
        adam.zero_grad()
        torch.sqrt(off * off + 1e-6).mean().backward()
        nn.utils.clip_grad_norm_(net.parameters(), .5)
        adam.step()
        with torch.no_grad():
            for m, n in zip(mean.parameters(), net.parameters()):
                m.lerp_(n, .001 if step > 2000 else .05)
        if step % 5000 == 4999:
            print(step + 1, "steps", flush=True)
    return mean


def write(net):
    values = np.concatenate([v.detach().cpu().numpy().ravel() for c in net.c for v in (c.weight, c.bias)])
    text = [t + ("f" if "." in t or "e" in t else ".f") for t in ("%.8g" % v for v in values)]
    lines = ["    " + ", ".join(text[i:i + 8]) + "," for i in range(0, len(text), 8)]
    OUT.write_text(HEAD + "\n".join(lines) + "\n};\n", encoding="utf-8", newline="\n")


HEAD = """#pragma once
// The network of AI upscale: the design of ArtCNN C4F8 by Artoriuz (MIT licence), trained further by this project for
// compressed video (tools/train_ai_upscale.py says how). Trained on pictures from Tears of Steel, Sintel and Big Buck
// Bunny, (c) Blender Foundation, CC BY 3.0, and from Sita Sings the Blues by Nina Paley, public domain.
// Layer by layer: [out][in][y][x], then the bias of each out.
inline constexpr float kAiNetwork[] = {
"""

if __name__ == "__main__":
    WORK.mkdir(parents=True, exist_ok=True)
    start = Network().released()
    fetch()
    pairs()
    write(train(start))
