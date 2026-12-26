# By hand, with the internet: the real player on real YouTube links, muted, in a small window that is not activated.
#   F5P_EXE=<build>\f5player.exe python tests/player_youtube.py <work folder> first <id> | next <id> [generator: tensor, intel, fsr]
# The other-quality step needs a video longer than a minute whose best quality is above the one it starts at.
# first: no add-on yet: the question, the download, the video, another quality, home. next: with the add-on of "first".
import os, re, sys, time

from player_links import Run, TAB, ENTER, ESC, BACK, RIGHT
from player_run import check, user

work, what, video = os.path.abspath(sys.argv[1]), sys.argv[2], sys.argv[3]
os.makedirs(work, exist_ok=True)
data = os.path.join(work, "data_real")
os.makedirs(data, exist_ok=True)
open(os.path.join(data, "settings.txt"), "w", newline="\n").write(
    "F5Low settings 1\nvolume=0.5\nmuted=1\ngenerator=" + (sys.argv[4] if len(sys.argv) > 4 else "") + "\nmultiplier=0\nneural=0\nstrength=1\n")
began = time.time()
p = Run(work, "real_" + what, ["https://youtu.be/" + video, "--render-size", "2560x1440"], clear=False, data="real")
user.SetWindowPos(p.window, None, 8, 8, 320, 180, 0x0004 | 0x0010)  # on the main screen: a second one has its own rate


def said(text):
    print("%5.1f s  %s" % (time.time() - began, text), flush=True)


if what == "first":
    p.wait(2.5)
    check(not os.listdir(os.path.join(data, "youtube")) and not p.count("add-on install|^resolve"), "nothing fetched before the click")
    p.picture(os.path.join(work, "ask.png"))
    said("yes")
    p.yes()
    p.until("^add-on installed", timeout=60)
    said("installed")
p.until("^resolve ")
p.until("^open at ", timeout=60)
said("opening")
p.wait(12)
p.picture(os.path.join(work, what + "_playing.png"))
p.keys(RIGHT, RIGHT, then=4)
p.keys(*[TAB] * 12)  # the quality button, as in player_links.py
p.keys(ENTER)
p.picture(os.path.join(work, what + "_quality.png"))
p.keys(ENTER, then=12)  # the first entry: the highest
p.picture(os.path.join(work, what + "_other.png"))
check(len(p.opened()) == 2 and p.opened()[1][0] > p.opened()[0][0] + 40, "another quality at the same place")
p.keys(ESC, BACK, then=1.5)
p.picture(os.path.join(work, what + "_home.png"))
print("opened", p.opened(), "title", p.title())
log = p.close()
print(log.summary)
for name in [os.path.join(data, n) for n in ("recent.txt", "settings.txt")] + [p.log, os.path.join(work, "real_" + what + ".stderr")]:
    check("googlevideo" not in open(name, encoding="utf-8", errors="replace").read(), "no stream address in " + os.path.basename(name))
print("\n".join(e for t, e in log.events if re.search("link|resolve|add-on|open at|notice|error|fail|lost|decodes", e)))
