# Subtitles in the real player, checked on its own back-buffer pictures. A test window (never activated), sound muted.
#   python tests/player_subs.py <ffmpeg.exe> <work folder> tracks | auto | broken | window | names | explore
# GPU: run each through tools/gpulock.sh.
import os, shutil, subprocess, sys

os.environ.setdefault("F5P_EXE", os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "build", "f5player.exe"))
from player_run import ROOT, SHOT, Player, check, client, commands, png  # noqa: E402

FONT = os.path.join(ROOT, "deps", "fonts", "chakra", "fonts", "ChakraPetch-Bold.ttf")
# one short line, a gap, then lines long enough that a seek lands in their middle (none older than the seek preroll)
LINES = ((1, 9), (52, 78), (78, 104), (104, 119))


def stamp(t, comma=","):
    return "%02d:%02d:%02d%s000" % (t // 3600, t // 60 % 60, t % 60, comma)


def srt(path, colour, word, place=""):
    with open(path, "w", encoding="utf-8") as f:
        for k, (a, b) in enumerate(LINES):
            f.write('%d\n%s --> %s\n%s<font color="%s">%s %s line</font>\n\n' %
                    (k + 1, stamp(a), stamp(b), place, colour, word, "short" if k == 0 else "long"))


def ass(path):
    head = """[Script Info]
ScriptType: v4.00+
PlayResX: 1280
PlayResY: 720

[V4+ Styles]
Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding
Style: Default,Chakra Petch,64,&H000000FF,&H000000FF,&H00000000,&H00000000,1,0,0,0,100,100,0,0,1,3,0,8,30,30,130,1

[Events]
Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text
"""
    t = lambda s: "%d:%02d:%02d.00" % (s // 3600, s // 60 % 60, s % 60)
    with open(path, "w", encoding="utf-8") as f:
        f.write(head)
        for a, b in LINES:
            f.write("Dialogue: 0,%s,%s,Default,,0,0,0,,ASS line in the attached font\n" % (t(a), t(b)))


def clips(ffmpeg, work):
    os.makedirs(work, exist_ok=True)
    for name, default in (("tracks", "default"), ("auto", "0")):
        out = os.path.join(work, name + ".mkv")
        srt(os.path.join(work, "in.srt"), "#00ff00", "SRT", "{\\an5}")
        ass(os.path.join(work, "in.ass"))
        srt(os.path.join(work, name + ".srt"), "#0000ff", "FILE")
        if not os.path.exists(out):
            subprocess.run([ffmpeg, "-y", "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i",
                            "color=c=0x303030:s=1280x720:r=24:d=120", "-f", "lavfi", "-i", "sine=d=120",
                            "-i", "in.srt", "-i", "in.ass", "-map", "0", "-map", "1", "-map", "2", "-map", "3",
                            "-c:v", "libx264", "-preset", "ultrafast", "-g", "48", "-c:a", "aac", "-c:s", "copy",
                            "-attach", FONT, "-metadata:s:t", "mimetype=application/x-truetype-font",
                            "-metadata:s:s:0", "title=Green", "-metadata:s:s:1", "title=Red",
                            "-disposition:s:0", default, "-disposition:s:1", "0", "-default_mode", "passthrough", out],
                           check=True, cwd=work)


def colours(path):
    """pixels of each subtitle colour: green, red, blue; and the box they are in"""
    head, data = open(path, "rb").read().split(b"\n", 1)
    width, height = map(int, head.split())
    found = {}
    r, g, b = data[0::4], data[1::4], data[2::4]
    for name, hit in (("green", lambda i: g[i] > 200 and r[i] < 30 and b[i] < 30),
                      ("red", lambda i: r[i] > 200 and g[i] < 25 and b[i] < 25),
                      ("blue", lambda i: b[i] > 200 and r[i] < 30 and g[i] < 30)):
        at = [i for i in range(width * height) if hit(i)]
        if len(at) > 200:
            xs, ys = [i % width for i in at], [i // width for i in at]
            found[name] = (min(xs), min(ys), max(xs), max(ys))
    return found, width, height


class Run:
    def __init__(self, work, name, args, data=True):
        if data:
            shutil.rmtree(os.path.join(work, "data"), ignore_errors=True)
            os.makedirs(os.path.join(work, "data"))
            open(os.path.join(work, "data", "settings.txt"), "w", newline="\n").write("F5Low settings 1\nmuted=1\n")
        self.p = Player(work, name, ["--debug-layer"] + args)
        self.p.size(1280, 720)
        self.count, self.shots = 0, []

    def shot(self, label, *want):
        """want: the colours to be seen; anything else must not be"""
        self.p.post(SHOT, then=0.6)
        raw = os.path.join(self.p.shots, "shot%d.rgba" % self.count)
        self.count += 1
        found, width, height = colours(raw)
        out = os.path.join(self.p.shots, "%02d-%s.png" % (self.count, label.replace(" ", "-")))
        png(raw, out)
        self.shots.append((label, out))
        check(sorted(found) == sorted(want), "%s: %s (%dx%d)" % (label, found or "no subtitle", width, height))
        return found, width, height

    def close(self):
        log = self.p.close()
        print(log.summary)
        check("debug errors 0" in log.summary and not log.has("fatal"), "no D3D12 debug errors, no failure")
        return log


def cpu(log):
    """cpu ms of the presents, and of those at the moments a line comes or goes"""
    p = [r for r in log.presents if r["playing"] and r["number"]]
    changes = [r for r in p if any(abs(r["media"] - t) < 0.08 for line in LINES for t in line)]
    v = sorted(r["cpu"] for r in p)
    print("  cpu ms per present: median %.3f p99 %.3f max %.3f; at a line's start or end: %s" %
          (v[len(v) // 2], v[int(len(v) * .99)], v[-1], " ".join("%.2f" % r["cpu"] for r in changes[:24]) or "none"))


# the tracks menu of tracks.mkv, in a 1280x720 window (read from the "explore" picture)
def pick(p, row):
    p.key(0x53)  # S
    p.click(*row, 0.8)


MENU = dict(off=(1060, 395), green=(1060, 431), red=(1060, 467), file=(1060, 503))


def tracks(work):
    r = Run(work, "tracks", [os.path.join(work, "tracks.mkv")])
    p = r.p
    p.wait(4.5)
    r.shot("embedded default at 5 s", "green")
    p.wait(6)
    r.shot("gap at 12 s")
    p.key(0x27)
    p.key(0x27)
    p.wait(3.5)
    r.shot("after a seek into a long line", "green")
    pick(p, MENU["red"])
    p.wait(3.5)
    r.shot("ASS track, attached font", "red")
    pick(p, MENU["file"])
    p.wait(3.5)
    r.shot("file beside", "blue")
    pick(p, MENU["off"])
    p.wait(3.5)
    r.shot("off")
    pick(p, MENU["green"])
    p.wait(3.5)
    r.shot("on again", "green")
    p.key(0x20)
    p.wait(1)
    r.shot("paused", "green")
    p.size(820, 700, 1.5)
    r.shot("paused, window resized", "green")
    p.size(1280, 720, 1.0)
    p.key(0x46, 1.5)
    found, width, height = r.shot("paused, full screen", "green")
    # a test window keeps its place: only the frame goes away
    check((width, height) == (1280, 720), "full screen without the frame: %dx%d" % (width, height))
    p.key(0x46, 1.5)
    r.shot("paused, window again", "green")
    for _ in range(6):
        p.key(0x25, 0.5)  # left
    p.wait(1.5)
    r.shot("paused, seeked into the gap")
    p.key(0x27, 2.5)
    r.shot("paused, seeked into the line", "green")
    r.close()


def auto(work):
    r = Run(work, "auto", [os.path.join(work, "auto.mkv")])
    r.p.wait(4.5)
    r.shot("no default track, file of the same name", "blue")
    r.p.wait(6)
    r.shot("gap")
    log = r.close()
    cpu(log)


def broken(work):
    """a subtitle file that cannot be read: the video plays, a notice says so"""
    clip = os.path.join(work, "broken.mkv")
    shutil.copy(os.path.join(work, "auto.mkv"), clip)
    with open(os.path.join(work, "broken.srt"), "wb") as f:
        f.truncate(40 << 20)  # over the limit
    r = Run(work, "broken", [clip])
    r.p.wait(1.5)
    r.shot("broken file, the notice")
    r.p.wait(4)
    log = r.close()
    check(log.has("subtitles: ") and log.has("notice These subtitles"), "said in the log and the window")
    check(any(x["playing"] and x["number"] > 100 for x in log.presents), "the video plays on")
    # hidden: no pictures made in between
    r = Run(work, "hidden", [clip])
    r.p.wait(3)
    r.p.click(1280 - 120, 24, 2.0)  # minimise
    import player_run
    player_run.user.ShowWindow(r.p.window, 4)
    player_run.user.SetWindowPos(r.p.window, 1, 0, 0, 0, 0, 0x0013)
    r.p.wait(3)
    log = r.close()
    applied = [e for _, e in log.events if e.startswith("apply ") or e in ("hidden", "visible")]
    print("  " + " | ".join(applied))
    h = applied.index("hidden")
    check(" x1 " in applied[h + 1] and " x1 " not in applied[-1], "hidden: x1; visible again: the multiplier is back")


def window(work):
    """the maximise button leaves full screen, a press that loses the capture ends, sleep pauses"""
    r = Run(work, "window", [os.path.join(work, "tracks.mkv")])
    p = r.p
    p.wait(3)
    width, height = client(p)
    p.key(0x46, 1.0)
    full = client(p)
    p.click(full[0] - 72, 24, 1.0)
    check(client(p) == (width, height) != full, "the maximise button leaves full screen: %s -> %s" % (full, client(p)))
    p.post(0x200, 0, (628 << 16) | 400, 0.1)  # the seek bar
    p.post(0x201, 1, (628 << 16) | 400, 0.3)
    p.post(0x215, 0, 0, 0.3)  # WM_CAPTURECHANGED
    p.key(0x20)  # a marker in the log (pause); what follows it must be nothing
    for x in (500, 700, 900):
        p.post(0x200, 0, (628 << 16) | x, 0.2)
    p.key(0x20)  # play again
    p.post(0x218, 4, 0, 1.5)  # WM_POWERBROADCAST, PBT_APMSUSPEND
    log = r.close()
    kinds = [c[0] for c in commands(log)]
    # one seek from the press (type 2), then only the pause and play of the marker
    check(kinds[-3:] == [2, 1, 0] and kinds.count(2) == 1, "after a lost capture the pointer no longer drags: %s" % kinds)
    last = [x for x in log.presents if x["number"]][-1]
    check(not last["playing"], "going to sleep pauses")


def names(work):
    """file and track names in letters the two UI fonts lack, for the eye"""
    clip = os.path.join(work, "映画 中文 테스트 ไทย.mkv")
    shutil.copy(os.path.join(work, "tracks.mkv"), clip)
    titles = ["日本語の字幕 · العربية", "עברית · ไทย · 한국어"]
    named = os.path.join(work, "named.mkv")
    subprocess.run([sys.argv[1], "-y", "-hide_banner", "-loglevel", "error", "-i", clip, "-map", "0", "-c", "copy",
                    "-metadata:s:s:0", "title=" + titles[0], "-metadata:s:s:1", "title=" + titles[1], named], check=True)
    os.replace(named, clip)
    r = Run(work, "names", [clip])
    r.p.wait(3)
    r.p.key(0x53, 1.0)
    r.p.post(SHOT, then=0.8)
    png(os.path.join(r.p.shots, "shot0.rgba"), os.path.join(r.p.shots, "01-names.png"))
    r.close()


def explore(work):
    r = Run(work, "explore", [os.path.join(work, "tracks.mkv")])
    r.p.wait(2)
    r.p.key(0x53)
    r.shot("menu", "green")
    r.p.key(0x1B)
    r.p.key(0x47)
    r.shot("panel", "green")
    r.close()


if __name__ == "__main__":
    ffmpeg, work, what = sys.argv[1], os.path.abspath(sys.argv[2]), sys.argv[3]
    clips(ffmpeg, work)
    globals()[what](work)
    sys.exit(check.failed != 0)
