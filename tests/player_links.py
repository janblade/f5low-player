# YouTube links in the window, driven as tests/player_run.py drives it: f5player_fake with its stand-in add-on and resolver
# (tests/fake_youtube.cpp), posted messages to the test window only. No internet, no clipboard: paste reads clipboard.txt.
#   python tests/player_links.py <work folder> flow | sites | failure | lost | cancel | secrets | shots <picture folder> [size..]
# "secrets" looks through everything the runs before it wrote in that work folder.
import os, re, shutil, sys, time

from player_run import Player, check, drop, png, user, ctypes, KEYDOWN, DPI, SHOT

CHAR, TEST_KEY = 0x102, 0x8066
TAB, ENTER, ESC, SPACE, BACK, LEFT, RIGHT, DOWN = 9, 13, 27, 32, 8, 37, 39, 40
WATCH = "https://www.youtube.com/watch?v="


class Run(Player):
    def __init__(self, work, name, args=(), clear=True, installed=False, marks=(), data=None):
        data = os.path.join(work, "data_" + (data or name))
        if clear:
            shutil.rmtree(data, ignore_errors=True)
        os.makedirs(os.path.join(data, "youtube"), exist_ok=True)
        if installed:
            open(os.path.join(data, "youtube", "fake-installed"), "w").close()
        for mark in marks:
            open(os.path.join(data, mark), "w").close()
        self.data = data
        self.errors = open(os.path.join(work, name + ".stderr"), "ab")
        # a second --data wins over the one Player gives
        # a small window in the screen's corner (the user may be watching): the controls are laid out for --render-size
        args = list(args)
        if "--render-size" not in args:
            args = ["--render-size", "1280x720"] + args
        super().__init__(work, name, ["--data", data] + args, stderr=self.errors)
        width, height = 320, 180
        user.SetWindowPos(self.window, None, user.GetSystemMetrics(0) - width, user.GetSystemMetrics(1) - height - 60, width, height,
                          0x0004 | 0x0010)  # no change of order, no activation

    def events(self):
        try:
            text = open(self.log, encoding="utf-8", errors="replace").read()
        except OSError:
            return []
        return [line.split("\t", 2)[2] for line in text.splitlines() if line.startswith("E\t")]

    def count(self, pattern):
        return sum(bool(re.search(pattern, e)) for e in self.events())

    def until(self, pattern, times=1, timeout=12):
        end = time.time() + timeout
        while self.count(pattern) < times and time.time() < end:
            self.wait(0.1)
        ok = self.count(pattern) >= times
        if not ok:
            check(False, "waited in vain for %r x%d; last events: %s" % (pattern, times, self.events()[-6:]))
        return ok

    def keys(self, *codes, then=0.2):
        for code in codes:
            self.post(KEYDOWN, code, 0, 0.08)
        self.wait(then)

    def type(self, words):
        for c in words:
            user.PostMessageW(self.window, CHAR, ord(c), 0)
        self.wait(0.3)

    def ctrl(self, letter):
        self.post(TEST_KEY, ord(letter), 1, 0.3)

    def clipboard(self, text):
        open(os.path.join(self.data, "clipboard.txt"), "w", encoding="utf-8").write(text)

    def field(self):  # Tab: minimise, maximise, close, Choose file, the box
        self.keys(*[TAB] * 5)

    def yes(self):  # behind a message Tab reaches its two buttons only
        self.keys(TAB, ENTER)

    def title(self):
        text = ctypes.create_unicode_buffer(400)
        user.GetWindowTextW(self.window, text, 400)
        return text.value

    def calls(self):
        path = os.path.join(self.data, "calls.txt")
        return open(path).read().split() if os.path.exists(path) else []

    def installed(self):
        return os.path.exists(os.path.join(self.data, "youtube", "fake-installed"))

    def picture(self, out):
        before = set(os.listdir(self.shots))
        self.post(SHOT, then=0.4)
        new = sorted(set(os.listdir(self.shots)) - before)
        check(len(new) == 1, "a picture for " + os.path.basename(out))
        if new:
            png(os.path.join(self.shots, new[0]), out)

    def opened(self):
        """the link opens of this run: (at, quality, paused)"""
        found = []
        for e in self.events():
            m = re.match(r"open at ([\d.]+) https://www\.youtube\.com/watch\?v=\S+ (\S+)( paused)?$", e)
            if m:
                found.append((float(m[1]), m[2], bool(m[3])))
        return found

    def screen_height(self):
        return [int(e.split("x")[-1]) for e in self.events() if e.startswith("screen ")][-1]


def by_screen(height):
    return next((name for h, name in ((2160, "2160p"), (1440, "1440p60"), (1080, "1080p"), (720, "720p")) if h <= height), "2160p")


def flow(work):
    p = Run(work, "flow")
    p.wait(1.5)
    p.field()
    p.type("not a link")
    p.keys(ENTER)
    check(p.count("^refused ") == 1 and not p.count("^link "), "typed words are refused under the box")
    p.keys(ord("O"))  # in the box: a letter, not the open dialog
    check(not p.count("open dialog"), "no shortcut fires while the box has the focus")
    p.ctrl("A")
    p.type("youtu.be/abcdefghij1")
    p.keys(ENTER)
    p.until("^link " + re.escape(WATCH) + "abcdefghij1$")
    p.wait(1.5)
    check(not p.installed() and not p.calls() and not p.count("add-on install|^resolve"), "nothing is fetched before the click")
    p.yes()
    p.until("add-on installed")
    p.until("^resolve ")
    p.until(r"^open at ")
    p.wait(2.5)
    best = by_screen(p.screen_height())
    check(p.installed() and p.calls() == ["abcdefghij1"], "downloaded, then the video went on by itself")
    check(p.opened() == [(0.0, best, False)], "starts with the best quality the screen holds (%s): %s" % (best, p.opened()))
    check(p.title() == "Fake film abcdefghij1", "the video's title on the window: " + p.title())

    # past 30 s, pause, and another quality: same place, still paused
    p.keys(RIGHT, RIGHT, then=1.0)
    p.keys(SPACE, then=0.5)
    # Tab: back, minimise, maximise, close, position, -10, play, +30, fps, tracks, speed, quality
    p.keys(*[TAB] * 12)
    p.keys(ENTER)  # the menu, its first entry in focus: 2160p
    other, downs = ("720p", 3) if best == "1080p" else ("1080p", 2)  # not the one it has
    p.keys(*[DOWN] * downs, ENTER, then=1.5)
    last = p.opened()[-1]
    check(len(p.opened()) == 2 and last[1] == other and last[2] and 58 < last[0] < 75, "the chosen quality at the same place, paused: %s" % (last,))
    check(p.calls() == ["abcdefghij1"], "a quality change asks YouTube for nothing")
    p.keys(ESC, BACK, then=1.0)  # Home
    check(p.count("command 18 ") == 1, "home")

    # opened again from the list, by paste and by drop: it goes on where it was, in the chosen quality
    p.keys(*[TAB] * 9, then=0.2)  # minimise, maximise, close, choose, box, play, update, remove, first card
    p.keys(ENTER)
    p.until(r"^open at ", 3)
    last = p.opened()[-1]
    check(p.count("command 17 ") == 1 and last[1] == other and 58 < last[0] < 75 and not last[2], "from the recent list: %s" % (last,))
    p.wait(1)
    p.clipboard("some words, no link")
    p.ctrl("V")
    p.wait(0.5)
    check(not p.count("^notice ") and p.count("^link ") == 2, "pasted words outside the box are ignored")
    p.clipboard("https://rr1---sn-x.googlevideo.com/videoplayback?sig=PASTEDSECRET\n")
    p.ctrl("V")
    p.until("^notice That is not a link")
    p.clipboard("  https://www.youtube.com/watch?v=zzzzzzzzzz2&t=5\r\n")
    p.ctrl("V")
    p.until(r"^open at ", 4)
    check(p.opened()[-1] == (0.0, other, False), "Ctrl+V while playing opens the link, the quality choice holds: %s" % (p.opened()[-1],))
    drop(p, "https://youtu.be/abcdefghij1")
    p.until(r"^open at ", 5)
    check(p.opened()[-1][0] > 58, "a dropped link")
    drop(p, "fake:fps=24")
    p.wait(1)
    check(p.title() == "fake:fps=24", "and a file after it: " + p.title())
    p.keys(BACK, then=0.8)
    drop(p, "file://C:/x.mp4")
    check(p.count("^refused That is not a link") == 2, "any other :// text is refused")
    p.close()

    recent = open(os.path.join(p.data, "recent.txt"), encoding="utf-8").read().splitlines()
    entry = [r.split("\t") for r in recent if r.startswith(WATCH + "abcdefghij1")]
    check(len(entry) == 1 and entry[0][5] == "Fake film abcdefghij1" and float(entry[0][1]) > 58, "recent keeps the watch link, title and place: %s" % entry)

    # the command line, and the choice of quality is forgotten with the program
    q = Run(work, "flow_cmdline", ["https://youtu.be/abcdefghij1"], clear=False, data="flow")
    q.until(r"^open at ")
    q.wait(0.5)
    check(q.opened()[0][1] == by_screen(q.screen_height()) and q.opened()[0][0] > 58, "a link on the command line: %s" % q.opened())
    q.close()
    r = Run(work, "flow_refused", ["https://rr1.googlevideo.com/videoplayback?sig=COMMANDLINESECRET"])
    r.wait(2)
    check(r.count("^refused ") == 1 and not r.count("^open at"), "any other link on the command line is refused")
    r.close()

    # the add-on line: Tab: minimise, maximise, close, choose, box, play, update, remove
    s = Run(work, "flow_addon", installed=True)
    s.wait(1.5)
    s.keys(*[TAB] * 7)
    s.keys(ENTER)
    s.until("add-on installed")
    check(not s.calls() and not s.count("^resolve"), "Update downloads and plays nothing")
    s.keys(ESC)
    s.keys(*[TAB] * 8)
    s.keys(ENTER)
    s.until("add-on remove")
    s.wait(1)
    check(not s.installed(), "Remove takes the add-on away")
    s.close()


def sites(work):
    """other sites than YouTube and Twitch: the log has their names only, a link that holds a key is not kept"""
    p = Run(work, "sites", ["http://www.example.org/watch/filmaaaaaa1?x=WATCHKEY#t"])
    p.until("^link example.org$")
    p.wait(1)
    check(not p.installed() and not p.calls(), "another site's page asks for the add-on first")
    p.yes()
    p.until(r"^open at 0\.0+ example\.org \S+$")
    p.wait(1.5)
    check(p.title() == "Fake film filmaaaaaa1", "and plays: " + p.title())
    p.close()
    kept = [r.split("\t")[0] for r in open(os.path.join(p.data, "recent.txt"), encoding="utf-8").read().splitlines() if r.startswith("http")]
    check(kept == ["https://www.example.org/watch/filmaaaaaa1?x=WATCHKEY"], "kept in the list, over https: %s" % kept)

    q = Run(work, "sites_file", ["https://cdn.example.org:8443/a/film.mp4?key=FILESECRET"])
    q.until(r"^open at 0\.0+ cdn\.example\.org ")
    q.wait(1.5)
    check(not q.installed() and not q.count("add-on"), "a link to a file does not ask for the add-on before it looks")
    q.close()
    q = Run(work, "sites_page", ["https://example.org/page.mp4"])
    q.until("^resolve example.org$")
    q.wait(1)
    check(not q.count("^open at"), "a page that looks like a file")
    q.yes()
    q.until(r"^open at ")
    check(q.installed(), "asks for the add-on, then plays")
    q.close()
    for n, bad in enumerate(("https://192.168.1.1/film.mp4", "https://router.local/film.mp4", "http://localhost:32400/film.mp4", "https://me:pass@example.org/film.mp4")):
        r = Run(work, "sites_no%d" % n, [bad])
        r.wait(1.5)
        check(r.count("^refused ") == 1 and not r.count("^link |^open at|^resolve"), "refused: " + bad)
        r.close()
    for run in (p, q):
        check("WATCHKEY" not in open(run.log, encoding="utf-8").read(), "no address in the log")
    listed = open(os.path.join(work, "data_sites_file", "recent.txt"), encoding="utf-8").read() if os.path.exists(os.path.join(work, "data_sites_file", "recent.txt")) else ""
    logs = open(os.path.join(work, "sites_file.log"), encoding="utf-8").read() if os.path.exists(os.path.join(work, "sites_file.log")) else "FILESECRET"
    check("FILESECRET" not in listed + logs, "a link with a key in it: not in the list, not in the log")


def failure(work):
    p = Run(work, "failure", marks=["fail-install"])
    p.wait(1.5)
    drop(p, "https://youtu.be/failaaaaaa1")
    p.wait(0.3)
    p.yes()
    p.until("^link failed: The download could not be written")
    check(not p.installed() and not p.calls(), "a failed download: nothing installed, nothing played")
    p.yes()  # Try again
    p.until("add-on installed")
    p.until("^link failed: This video is private")
    check(p.installed() and not p.opened(), "a refused video says why")
    p.yes()
    p.until(r"^open at ")
    check(p.calls() == ["failaaaaaa1"] * 2, "Try again asks again and plays")
    p.close()

    p = Run(work, "failure_cancel", marks=["slow-install"])
    p.wait(1.5)
    drop(p, "https://youtu.be/abcdefghij1")
    p.wait(0.3)
    p.yes()
    p.until("add-on install")
    p.keys(ESC, then=2.0)
    check(p.count("^card no") == 1 and not p.installed() and not p.calls() and not p.opened(), "Cancel stops the download")
    drop(p, "https://youtu.be/abcdefghij1")
    p.wait(0.5)
    p.keys(TAB, TAB, ENTER, then=1.0)  # the second button: Not now
    check(p.count("^card no") == 2 and p.count("add-on install") == 1, "Not now downloads nothing")
    p.close()


def lost(work):
    p = Run(work, "lost", ["https://youtu.be/onceaaaaaa1"], installed=True)
    p.until("^source lost at ", timeout=15)
    p.until(r"^open at ", 2)
    p.wait(3)
    at = p.opened()[-1]
    check(p.calls() == ["onceaaaaaa1"] * 2 and 3.5 < at[0] < 5.5 and at[1] == p.opened()[0][1] and not at[2],
          "lost once: resolved again, same quality, same place: %s" % p.opened())
    check(p.count("^link failed") == 0 and p.count("^notice ") >= 1, "no error; the pipeline's sentence was shown")
    p.close()

    p = Run(work, "lost_twice", ["https://youtu.be/twiceaaaaa1"], installed=True)
    p.until("^link failed: The connection to YouTube was lost again", timeout=20)
    p.wait(3)
    check(p.calls() == ["twiceaaaaa1"] * 2 and p.count("^source lost") == 2, "lost again within 30 s: no third try by itself: %s" % p.calls())
    p.yes()
    p.until(r"^open at ", 3)
    check(p.opened()[-1][0] > 7, "Try again goes on from there: %s" % (p.opened()[-1],))
    p.until("^source lost", 3)
    p.until("^resolve ", 4)  # and it has a retry of its own again
    p.keys(ESC, then=1.5)
    check(p.title() == "F5Low Player" and len(p.opened()) == 3, "Cancel during the retry goes home")
    p.close()
    recent = open(os.path.join(p.data, "recent.txt"), encoding="utf-8").read()
    check(WATCH + "twiceaaaaa1" in recent, "the place is kept")


    p = Run(work, "lost_at_open", ["https://youtu.be/goneaaaaaa1"], installed=True)
    p.until("^link failed: The connection to YouTube was lost again", timeout=15)
    p.wait(2)
    check(p.calls() == ["goneaaaaaa1"] * 2, "refused at the open: one more try, then a message: %s" % p.calls())
    p.keys(ESC, then=1.0)
    check(p.title() == "F5Low Player", "Close goes home: " + p.title())
    p.close()


def live(work):
    p = Run(work, "live", ["https://www.twitch.tv/Livechan"], installed=True)
    p.until(r"^open at ")
    opens = lambda: [e for e in p.events() if e.startswith("open at ")]
    check(re.match(r"open at 0\.0+ https://www\.twitch\.tv/livechan ", opens()[0]) is not None, "a Twitch channel opens: %s" % opens())
    p.wait(1.5)
    p.keys(RIGHT, LEFT, 0xDD, then=0.3)  # forward, back, faster: a live stream only goes on
    check(not p.count("^command 2 |^command 5 "), "no seeking and no speed")
    p.keys(SPACE, then=2)
    p.keys(SPACE, then=1)
    check(len(opens()) == 1, "after a short pause it goes on where it was")
    p.keys(SPACE, then=11)
    p.keys(SPACE, then=1)
    check(len(opens()) == 2 and " 0.0" in opens()[1] and p.calls() == ["livechan"], "after a long pause it goes on live, without asking again: %s" % opens())
    p.keys(BACK, then=1)
    recent = open(os.path.join(p.data, "recent.txt"), encoding="utf-8").read()
    check("https://www.twitch.tv/livechan\t0\t0\t" in recent, "the recent list has the channel, without a place")
    p.close()

    p = Run(work, "live_end", ["https://www.youtube.com/@liveender/live"], installed=True)
    p.until("^live over", timeout=20)
    p.wait(0.5)
    check(p.count("^source lost") == 1 and p.count("^resolve ") == 2, "a stream that stops is looked up once")
    p.keys(ESC, then=1)
    check(p.title() == "F5Low Player", "and Close goes home")
    p.close()


def cancel(work):
    p = Run(work, "cancel", installed=True)
    p.wait(1.5)
    drop(p, "https://youtu.be/abcdefghij1")
    p.until("^resolve ")
    drop(p, "fake:fps=30")  # a file, while the resolve runs
    p.wait(3)
    check(p.title() == "fake:fps=30" and not p.opened(), "opening a file cancels the link: " + p.title())
    drop(p, "https://youtu.be/slowaaaaaa1")
    p.until("^resolve ", 2)
    drop(p, "https://youtu.be/bbbbbbbbbb2")  # another link while one runs
    p.until(r"^open at .*youtube", timeout=8)  # the file's open is in the log already
    check(p.title() == "Fake film bbbbbbbbbb2", "the newest link wins: " + p.title())
    p.keys(BACK, then=0.5)
    drop(p, "https://youtu.be/slowaaaaaa1")
    p.wait(0.5)
    p.keys(ESC, then=1.0)
    check(p.count("^card no") == 1 and len(p.opened()) == 1, "Cancel during the resolve")
    p.close()

    for name, mark, link in (("close_install", ["slow-install"], "abcdefghij1"), ("close_resolve", [], "slowaaaaaa1")):
        p = Run(work, name, installed=not mark, marks=mark)
        p.wait(1.5)
        drop(p, "https://youtu.be/" + link)
        p.wait(0.3)
        if mark:
            p.yes()
        p.until("^resolve |add-on install")
        p.wait(0.5)
        start = time.time()
        p.close()  # raises if it does not end
        took = time.time() - start
        check(took < 2 and p.process.poll() == 0, "closing during %s: gone after %.2f s" % (name[6:], took))


def secrets(work):
    """the stand-in's stream addresses hold "googlevideo" and SECRET: neither may be in anything the player wrote"""
    files, found = 0, []
    for folder, _, names in os.walk(work):
        for name in names:
            if name == "clipboard.txt":  # what the test pasted
                continue
            files += 1
            data = open(os.path.join(folder, name), "rb").read()
            if b"googlevideo" in data or b"SECRET" in data or "googlevideo".encode("utf-16-le") in data:
                found.append(os.path.join(folder, name))
    logs = [f for f in os.listdir(work) if f.endswith(".log")]
    check(len(logs) >= 8 and os.path.exists(os.path.join(work, "data_lost", "recent.txt")), "the runs before this one are there (%d logs)" % len(logs))
    check(not found, "no stream address in %d files: %s" % (files, found))


def shots(work, out, *only):
    os.makedirs(out, exist_ok=True)
    for tag, dpi, render in (("100", 96, "1280x720"), ("150", 144, "1920x1080"), ("100_small", 96, "640x360"),
                             ("150_small", 144, "960x540"),
                             ("200", 192, "2560x1440"), ("200_small", 192, "1280x720")):
        if only and tag not in only:
            continue
        def start(name, args=(), **kw):
            p = Run(work, "shot_" + name, ["--render-size", render] + list(args), **kw)
            p.post(DPI, dpi)  # 96 too: the screen may be at another scale
            p.wait(1.5)
            return p

        picture = lambda p, name: p.picture(os.path.join(out, "%s_%s.png" % (name, tag)))

        p = start("first")
        picture(p, "home")
        p.field()
        p.type("example.com/video")
        p.keys(ENTER)
        picture(p, "home_not_a_link")
        p.ctrl("A")
        p.type("https://www.youtube.com/watch?v=abcdefghij1")
        picture(p, "home_typing")
        p.keys(ENTER, then=0.5)
        picture(p, "ask")
        p.yes()
        p.wait(0.6)
        picture(p, "installing")
        p.until("^resolve ")
        picture(p, "resolving")
        p.until(r"^open at ")
        p.wait(1.0)
        p.keys(SPACE, then=0.5)
        picture(p, "playing_link")
        p.keys(*[TAB] * 12)
        p.keys(ENTER)
        picture(p, "quality_menu")
        p.keys(ESC, ESC, BACK, then=1.0)
        picture(p, "home_installed_recent")
        p.close()

        p = start("fail", marks=["fail-install"])
        drop(p, "https://youtu.be/abcdefghij1")
        p.yes()
        p.until("^link failed")
        picture(p, "install_failed")
        p.close()

        p = start("slow", installed=True, marks=["slow-install"])
        p.keys(*[TAB] * 7)
        p.keys(ENTER, then=0.8)
        picture(p, "updating")
        p.close()

        p = start("lost", ["https://youtu.be/twiceaaaaa1"], installed=True)
        p.until("^source lost", timeout=15)
        p.wait(0.2)
        picture(p, "lost_resolving")
        p.until("^link failed", timeout=20)
        picture(p, "lost_twice")
        p.close()

        p = start("host", ["https://youtu.be/hostaaaaaa1"], installed=True)
        p.until(r"^open at ")
        p.wait(0.5)
        p.keys(SPACE, then=0.5)
        picture(p, "hostile_title")
        check(p.title().startswith('<button data-cmd="close">{{x}}</button> & "quotes"'), "the title as it is: " + p.title())
        drop(p, "https://192.168.1.1/x")
        picture(p, "refused_while_playing")
        p.close()


if __name__ == "__main__":
    work = os.path.abspath(sys.argv[1])
    os.makedirs(work, exist_ok=True)
    globals()[sys.argv[2]](work, *sys.argv[3:])
    sys.exit(check.failed != 0)
