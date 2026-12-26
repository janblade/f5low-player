# By hand, with the internet: the real player on a live stream (or a Twitch recording / clip), muted, in a small window that
# is not activated. The add-on must be there (player_youtube.py ... first).
#   F5P_EXE=<build>\f5player.exe python tests/player_live.py <work folder> <link> [seconds] [pause: seconds]
import os, re, sys, time

from player_links import Run, BACK
from player_run import check, user

SPACE = 0x20
work, link = os.path.abspath(sys.argv[1]), sys.argv[2]
seconds, pause = float(sys.argv[3]) if len(sys.argv) > 3 else 30, float(sys.argv[4]) if len(sys.argv) > 4 else 0
name = "live_" + re.sub(r"\W", "_", link.split("//")[-1])[-30:]
data = os.path.join(work, "data_real")
open(os.path.join(data, "settings.txt"), "w", newline="\n").write("F5Low settings 1\nvolume=0.5\nmuted=1\ngenerator=\nmultiplier=0\nneural=0\nstrength=1\n")
p = Run(work, name, [link, "--render-size", "1920x1080"], clear=False, data="real")
user.SetWindowPos(p.window, None, 8, 8, 320, 180, 0x0004 | 0x0010)
p.until("^open at ", timeout=60)
p.wait(8)
p.picture(os.path.join(work, name + "_1.png"))
p.wait(seconds)
if pause:
    p.keys(SPACE, then=pause)
    p.picture(os.path.join(work, name + "_paused.png"))
    p.keys(SPACE, then=12)
p.picture(os.path.join(work, name + "_2.png"))
p.keys(BACK, then=1.5)
p.picture(os.path.join(work, name + "_home.png"))
print("opened", p.opened(), "title", ascii(p.title()))
log = p.close()
print(log.summary)
for file in [os.path.join(data, n) for n in ("recent.txt", "settings.txt", "log.txt")] + [p.log, os.path.join(work, name + ".stderr")]:
    words = open(file, encoding="utf-8", errors="replace").read()
    check(not re.search("googlevideo|ttvnw|cloudfront", words), "no stream address in " + os.path.basename(file))
print("\n".join("%8.2f %s" % (t, e) for t, e in log.events if re.search("link|resolve|open at|notice|error|fail|lost|stuck|apply|state", e))[:3000])
print(open(os.path.join(work, name + ".stderr"), encoding="utf-8", errors="replace").read()[-1200:])
