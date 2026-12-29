# YouTube links in the window, driven as tests/player_run.py drives it: f5player_fake with its stand-in add-on and resolver
# (tests/fake_youtube.cpp), posted messages to the test window only. No internet, no clipboard: paste reads clipboard.txt.
#   python tests/player_links.py <work folder> <case> | shots <picture folder> [size..]
# The cases: home flow sites source failure lost live cancel end search browser playlist twitch crunchyroll pointer pictures recents apart browse secrets.
# "secrets" looks through everything the runs before it wrote in that work folder.
import os, re, shutil, sys, time

from player_run import Player, check, drop, png, used, user, ctypes, KEYDOWN, DPI, SHOT

CHAR, TEST_KEY = 0x102, 0x8066
TAB, ENTER, ESC, SPACE, BACK, LEFT, UP, RIGHT, DOWN = 9, 13, 27, 32, 8, 37, 38, 39, 40
PAGE_UP, PAGE_DOWN, DELETE = 33, 34, 46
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
        scale = user.GetDpiForWindow(self.window) / 96
        width, height = int(640 * scale), int(360 * scale)  # the smallest it takes (Window.cpp)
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

    def drawn(self):
        """The log is ahead of the window: an event is written before what it changed is drawn, and a key that comes in between
        goes to what was there before. A picture is taken of a frame drawn after it was asked for: once it is there, so is the change."""
        self.post(SHOT, then=0)
        self.until("^shot$", self.count("^shot$") + 1)

    def keys(self, *codes, then=0.2):
        for code in codes:
            self.post(KEYDOWN, code, 0, 0.08)
        self.wait(then)

    def type(self, words):
        for c in words:
            user.PostMessageW(self.window, TEST_KEY, 0xE7, 0)  # VK_PACKET: a key comes before every character
            user.PostMessageW(self.window, CHAR, ord(c), 0)
        self.wait(0.3)

    def ctrl(self, letter):
        self.post(TEST_KEY, ord(letter), 1, 0.3)

    def clipboard(self, text):
        open(os.path.join(self.data, "clipboard.txt"), "w", encoding="utf-8").write(text)

    def field(self):  # Tab: minimise, maximise, close, source, tab, Open a file, the box (no folders)
        self.keys(*[TAB] * 7)

    def other_tab(self):
        self.post(TEST_KEY, TAB, 1, 0.3)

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
    p.ctrl("2")  # YouTube has a recent one now: its first card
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

    entry = [r.split("\t") for r in lines(p, "history.txt") if r.startswith(WATCH + "abcdefghij1")]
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

    # the add-on line: Tab: minimise, maximise, close, source, tab, open, box, play, update, remove
    s = Run(work, "flow_addon", installed=True)
    s.wait(1.5)
    s.keys(*[TAB] * 9)
    s.keys(ENTER)
    s.until("add-on installed")
    s.drawn()
    check(not s.calls() and not s.count("^resolve"), "Update downloads and plays nothing")
    s.keys(TAB, ENTER)
    s.until("add-on remove")
    s.wait(1)
    check(not s.installed(), "Remove takes the add-on away")
    s.close()


def home(work):
    """Local: the recent list, a folder; the pasted link; and what comes back after a restart"""
    films = os.path.join(work, "films & <none>".replace("<", "&lt;").replace(">", "&gt;"))
    shutil.rmtree(films, ignore_errors=True)
    os.makedirs(os.path.join(films, "inside.mkv"))
    for name in ("one.mkv", "Two {{x}}.MP4", "&lt;b&gt; %s.webm", "notes.txt"):
        open(os.path.join(films, name), "w").close()
    first = "&lt;b&gt; %s.webm"
    path = lambda name: os.path.join(films, name)
    recent = lambda: [r.split("\t")[0] for r in lines(p, "recent.txt")[1:]]
    others = lambda: [r.split("\t")[0] for r in lines(p, "history.txt")[1:]]  # YouTube's and Twitch's have their own file
    opens = lambda: [re.match(r"open at ([\d.]+) (.*)$", e).groups() for e in p.events() if e.startswith("open at ")]

    p = Run(work, "home", installed=True)
    p.wait(1.5)
    drop(p, "https://youtu.be/abcdefghij1")
    p.until(r"^open at .*abcdefghij1")
    p.wait(1)
    drop(p, path("one.mkv"))
    p.wait(1)
    p.keys(RIGHT, RIGHT, then=1)
    p.keys(BACK, then=0.8)
    check(lines(p, "folders.txt")[1:] == [films], "the folder is remembered: %s" % lines(p, "folders.txt"))
    p.ctrl("1")
    p.keys(TAB, ENTER, then=0.8)  # Open a file, the folder
    p.keys(ENTER, then=1)
    check(opens()[-1] == ("0.000000", first[:-5]), "the folder's first video by name plays: %s" % (opens()[-1],))
    p.keys(BACK, then=0.8)
    check(recent() == [path(first), path("one.mkv")] and others() == [WATCH + "abcdefghij1"], "all three are kept: %s %s" % (recent(), others()))
    p.keys(ESC, then=0.3)
    p.other_tab()
    p.keys(DOWN, RIGHT, ENTER, then=1)  # the second card
    check(opens()[-1][1] == "one" and 55 < float(opens()[-1][0]) < 75, "from the card it goes on where it was: %s" % (opens()[-1],))
    p.keys(BACK, then=0.8)
    p.ctrl("1")
    p.keys(DELETE, then=0.5)
    check(recent() == [path(first)] and others() == [WATCH + "abcdefghij1"], "Delete removes the card in focus: %s %s" % (recent(), others()))
    p.keys(DOWN, ENTER, then=0.4)  # Clear this list
    p.keys(ESC, then=0.4)
    check(len(recent()) == 1, "it asks first")
    p.keys(ENTER, then=0.4)
    p.yes()
    p.wait(0.4)
    check(not recent() and others() == [WATCH + "abcdefghij1"], "Clear takes Local's entries only: %s %s" % (recent(), others()))

    p.ctrl("3")
    tabs = lambda: [l for l in lines(p, "settings.txt") if l.startswith("tabs=")]
    kept = tabs()
    p.clipboard("some words")
    p.ctrl("V")
    p.clipboard("https://youtu.be/bbbbbbbbbb2")
    p.ctrl("V")
    check(p.count("^link ") == 1, "a pasted link waits in the box")
    check(kept == ["tabs=0 0 0 0"] and tabs() == kept, "it shows Browse and leaves the tab the user picked: %s %s" % (kept, tabs()))
    p.keys(ENTER)
    p.until("^link .*bbbbbbbbbb2$")
    p.until(r"^open at .*bbbbbbbbbb2")
    p.drawn()
    p.keys(BACK, then=0.5)
    p.ctrl("2")
    p.other_tab()  # YouTube, Browse
    p.close()

    # Enter on the bar's and on the tabs' one stop picks what is picked: the log tells which
    def place(name):
        q = Run(work, name, clear=False, data="home")
        q.wait(1.5)
        q.keys(TAB, TAB, TAB, TAB, ENTER, TAB, ENTER)
        found = [int(e.split()[2].split(".")[0]) for e in q.events() if re.match("command (50|51) ", e)]
        return q, found
    p, found = place("home_again")
    check(found == [1, 1], "a restart: YouTube, Browse: %s" % found)
    check(others() == [WATCH + "bbbbbbbbbb2", WATCH + "abcdefghij1"] and not recent(), "the list as it was left: %s %s" % (others(), recent()))
    p.ctrl("1")
    p.close()
    p, found = place("home_third")
    check(found == [0, 1], "Local with nothing in its list: Browse: %s" % found)
    p.close()
    log = "".join(open(os.path.join(work, n + ".log"), encoding="utf-8").read() for n in ("home_again", "home_third"))
    log += open(os.path.join(p.data, "log.txt"), encoding="utf-8").read()
    check("films" not in log and "Two" not in log, "no folder and no file name in the log")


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
        r.until("^refused ")  # a busy computer starts slowly
        r.wait(0.5)
        check(r.count("^refused ") == 1 and not r.count("^link |^open at|^resolve"), "refused: " + bad)
        r.close()
    for run in (p, q):
        check("WATCHKEY" not in open(run.log, encoding="utf-8").read(), "no address in the log")
    listed = open(os.path.join(work, "data_sites_file", "recent.txt"), encoding="utf-8").read() if os.path.exists(os.path.join(work, "data_sites_file", "recent.txt")) else ""
    logs = open(os.path.join(work, "sites_file.log"), encoding="utf-8").read() if os.path.exists(os.path.join(work, "sites_file.log")) else "FILESECRET"
    check("FILESECRET" not in listed + logs, "a link with a key in it: not in the list, not in the log")


def source(work):
    """a source that does not exist and means no good (tests/made_up_source.h), through the window's own ways"""
    SITE = "https://made-up.example/"
    p = Run(work, "source")
    p.wait(1.5)
    drop(p, SITE + "refused")
    p.until("^cannot play yet: Playing this is not set up yet.$")
    check(p.count("^resolve made-up.example$") == 1 and not p.count("add-on|^link failed"), "it needs no add-on, and says why it does not play")
    p.keys(TAB, ENTER, then=0.5)  # the card's one button
    check(p.count("^card no") == 1 and p.count("^resolve ") == 1, "Close, and no second try")
    drop(p, SITE + "nowhere")
    p.until("^cannot play: This cannot work on this PC.$")
    check(p.count("^resolve ") == 1, "one that cannot work here is not asked")
    p.keys(ESC, then=0.3)
    drop(p, SITE + "file")
    p.until("^link failed: Made-up sent an answer")
    p.keys(ESC, then=0.3)
    check(p.title() == "F5Low Player" and not p.count("^open at"), "a file of this computer in its answer is not opened")
    drop(p, SITE + "never")
    p.until("^resolve made-up.example$", 3)
    p.wait(1)
    p.keys(ESC, then=0.5)
    check(p.count("^card no") == 4, "Cancel while it does not answer")
    drop(p, SITE + "film")
    p.until("^open at .*made-up.example 720p")
    p.wait(1.5)
    check(p.title() == '<button data-cmd="close">{{x}}</button> &', "its title is text, without what cannot be seen: " + p.title())
    p.keys(BACK, then=0.8)
    p.ctrl("1")
    recent = lines(p, "history.txt")[1:]
    check(len(recent) == 1 and not lines(p, "recent.txt")[1:] and recent[0].startswith(SITE + "film\t"), "only what played is kept: %s" % recent)
    drop(p, SITE + "never")
    p.wait(0.5)
    start = time.time()
    p.close()
    check(time.time() - start < 2, "closed while it does not answer")
    check("SECRET" not in open(p.log, encoding="utf-8").read(), "no stream address in the log")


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
    recent = open(os.path.join(p.data, "history.txt"), encoding="utf-8").read()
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
    recent = open(os.path.join(p.data, "history.txt"), encoding="utf-8").read()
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


def lines(p, name):
    path = os.path.join(p.data, name)
    return open(path, encoding="utf-8").read().splitlines() if os.path.exists(path) else []


def end(work):
    """the end card: the channel's list, a refused row, a row that plays; and a local file's"""
    p = Run(work, "end", ["https://youtu.be/shortaaaaa1"], installed=True)
    p.until(r"^open at ")
    p.wait(1)
    check(not lines(p, "lists.txt"), "no list is asked for while the video plays")
    p.until("^state ended")
    p.until("^listed 8$")
    check(lines(p, "lists.txt") == ["cUCaaaaaaaaaaaaaaaaaaaaaa"], "one list, of the video's channel: %s" % lines(p, "lists.txt"))
    p.wait(2)
    check(p.title() == "Fake film shortaaaaa1" and len(p.opened()) == 1, "nothing plays by itself")
    p.keys(DOWN, RIGHT, DOWN, ENTER)  # Play again, the list, its second row
    p.until("^link failed: This video is private")
    check(p.title() == "Fake film shortaaaaa1", "a refused row leaves the video where it is")
    p.drawn()  # the card shows: before that Tab goes to what it covers
    p.keys(TAB, TAB, ENTER, then=0.5)  # Try again, Open in browser
    check(lines(p, "browser.txt") == [WATCH + "failrowaaa2"], "Open in browser: %s" % lines(p, "browser.txt"))
    p.keys(ENTER)  # the same row has the focus again; this time it works
    p.until(r"^open at .*failrowaaa2 ")
    p.wait(1)
    check(p.title() == "Fake film failrowaaa2" and len(lines(p, "lists.txt")) == 1, "the row plays: " + p.title())
    p.close()

    p = Run(work, "end_again", ["https://youtu.be/shortaaaaa1"], installed=True)
    p.until("^listed 8$", timeout=15)
    p.keys(SPACE, then=1)
    p.until("^state ended", 2)
    p.wait(1.5)
    check(len(lines(p, "lists.txt")) == 1, "Play again: the list comes from memory")
    p.keys(DOWN, RIGHT, ENTER, then=0.4)
    p.keys(ESC, then=0.5)
    check(p.title() == "Fake film shortaaaaa1" and p.count("^card no") == 1, "Cancel while a row is looked up: the end card is still there")
    p.keys(ESC, then=1)
    check(p.title() == "F5Low Player", "Escape goes home: " + p.title())
    p.close()

    p = Run(work, "end_nolist", ["https://youtu.be/shortnolist"], installed=True)
    p.until("^listed 0: YouTube did not answer", timeout=15)
    p.wait(2)
    check(len(lines(p, "lists.txt")) == 1, "a failed list is not asked for again by itself")
    p.close()

    p = Run(work, "end_file", ["fake:fps=24,dur=3"], installed=True)
    p.until("^state ended", timeout=12)
    p.wait(1)
    check(not lines(p, "lists.txt"), "a local file asks nobody for anything")
    p.keys(DOWN, ENTER, then=1)
    check(p.count("^state playing") == 2, "and plays again")
    p.close()


def search(work):
    p = Run(work, "search")
    p.wait(1.5)
    p.keys(ord("Y"), then=1)
    check(not p.count("add-on install") and not p.installed(), "without the add-on Home says so and downloads nothing by itself")
    p.keys(ENTER)  # the pane's one button
    p.until("add-on installed")
    p.drawn()
    check(not lines(p, "lists.txt") and not p.calls(), "then nothing is asked for: there are no words yet")
    p.keys(ord("Y"), then=0.3)
    p.type("HIDDENWORDS")
    p.keys(ENTER)
    p.until("^listed 8$")
    check(lines(p, "lists.txt") == ["sHIDDENWORDS"], "then searches: %s" % lines(p, "lists.txt"))
    p.keys(ord("Y"), then=0.2)
    p.keys(ord("Y"), then=0.2)
    p.ctrl("A")
    p.type("slow")
    p.keys(ENTER, then=0.5)
    p.ctrl("A")
    p.type("cats")
    p.keys(ENTER)
    p.until("^listed 8$", 2)
    p.ctrl("A")
    p.type("HIDDENWORDS")
    p.keys(ENTER, then=1.5)
    check(lines(p, "lists.txt") == ["sHIDDENWORDS", "sslow", "scats"], "the newest search wins, the same words come from memory: %s" % lines(p, "lists.txt"))
    p.keys(DOWN, ENTER)
    p.until(r"^open at .*rowaaaaaaa1 ")
    p.wait(1)
    check(p.title() == "Fake film rowaaaaaaa1", "a result plays: " + p.title())
    p.keys(ord("Y"), then=0.3)
    p.keys(DOWN, DOWN, ENTER)
    p.until("^link failed: This video is private")
    p.keys(ESC, then=0.5)
    check(p.title() == "Fake film rowaaaaaaa1" and p.count("^state ended") == 0, "a refused result leaves the playing video alone")
    p.close()
    log = open(p.log, encoding="utf-8").read() + open(os.path.join(p.data, "log.txt"), encoding="utf-8").read()
    check("HIDDENWORDS" not in log and "cats" not in log, "the words are not in the log")

    p = Run(work, "search_no")
    p.wait(1.5)
    drop(p, "fake:fps=24")
    p.wait(1)
    p.keys(ord("Y"))
    p.type("cats")
    p.keys(ENTER, then=0.5)
    p.keys(ESC, then=0.5)
    check(p.title() == "fake:fps=24" and not p.installed(), "Not now leaves the playing file alone: " + p.title())
    p.keys(ord("Y"), then=0.3)
    p.ctrl("A")
    p.type("cats")
    p.keys(ENTER, then=0.5)
    check(not lines(p, "lists.txt") and not p.installed(), "beside a video a search without the add-on asks first")
    p.yes()
    p.until("add-on installed")
    p.until("^listed 8$")
    check(lines(p, "lists.txt") == ["scats"] and p.title() == "fake:fps=24", "then searches: %s" % lines(p, "lists.txt"))
    p.close()


def browser(work):
    """the sites on Home, and the link copied there"""
    ACTIVATE = 6
    p = Run(work, "browser", installed=True)
    p.clipboard("https://youtu.be/oldaaaaaaa1")
    p.wait(1.5)
    p.post(ACTIVATE, 1, 0, 0.3)
    check(not p.count("^offer"), "no look at the clipboard before a site was opened")
    p.ctrl("2")
    p.keys(TAB, TAB, ENTER, then=0.5)  # the field, Search, YouTube in the browser
    check(lines(p, "browser.txt") == ["https://www.youtube.com/"], "the site opens in the browser: %s" % lines(p, "browser.txt"))
    p.post(ACTIVATE, 0, 0, 0.2)
    p.post(ACTIVATE, 1, 0, 0.3)
    check(not p.count("^offer"), "nothing copied since: no offer")
    p.clipboard("https://youtu.be/newaaaaaaa1")
    p.post(ACTIVATE, 1, 0, 0.3)
    check(p.count("^offer") == 1 and not p.count("^link"), "a copied link is offered, not played")
    p.keys(ESC, then=0.3)
    p.clipboard("https://youtu.be/newaaaaaaa2")
    p.post(ACTIVATE, 1, 0, 0.3)
    check(p.count("^offer") == 1, "after No the clipboard is left alone")
    p.keys(ENTER, then=0.4)  # the site's button has the focus again
    p.clipboard("https://www.youtube.com/watch?v=newaaaaaaa3 ")
    p.post(ACTIVATE, 1, 0, 0.3)
    p.yes()
    p.until(r"^open at .*newaaaaaaa3 ")
    p.wait(0.5)
    check(p.title() == "Fake film newaaaaaaa3", "Yes plays it: " + p.title())
    p.keys(BACK, then=0.8)
    p.ctrl("1")
    p.keys(*[TAB] * 5, ENTER, then=0.4)  # open, box, play, update, remove, the first site
    check(lines(p, "browser.txt")[-1] == "https://www.dailymotion.com/", "another site: %s" % lines(p, "browser.txt")[-1:])
    p.clipboard("my PASSWORDHIDDEN")
    p.post(ACTIVATE, 1, 0, 0.3)
    p.clipboard("https://youtu.be/newaaaaaaa4")
    p.post(ACTIVATE, 1, 0, 0.3)
    check(p.count("^offer") == 2, "other words are not offered, and it looks once only")
    p.close()


def playlist(work):
    """a playlist: in order, the countdown, cancelled, next and previous, and one request for all of it"""
    LIST = "PLabcdefghijkl"
    p = Run(work, "playlist", ["https://www.youtube.com/playlist?list=" + LIST], installed=True)
    p.until(r"^open at .*shortlista1 ", timeout=15)
    p.until("^up next$", timeout=15)
    p.wait(2)
    check(p.title() == "Fake film shortlista1", "the first one plays, then it waits")
    p.until(r"^open at .*shortlista2 ", timeout=15)
    p.until("^up next$", 2, timeout=15)
    p.drawn()  # before that Escape goes home
    p.keys(ESC, then=6)
    check(p.title() == "Fake film shortlista2" and p.count("^open at") == 2, "Escape: nothing starts by itself")
    p.keys(PAGE_DOWN)
    p.until(r"^open at .*rowlistaaa3 ")
    p.keys(PAGE_DOWN, then=0.5)
    p.keys(PAGE_UP)
    p.until(r"^open at .*shortlista2 ", 2)
    check(lines(p, "lists.txt") == ["p" + LIST], "one list, and no channel's: %s" % lines(p, "lists.txt"))
    p.keys(BACK, then=0.5)
    p.keys(BACK, then=0.5)
    p.close()

    p = Run(work, "playlist_in", ["https://youtu.be/shortlista2?list=" + LIST], installed=True)
    p.until(r"^open at .*shortlista2 ")
    p.until("^listed 3$")
    p.until("^up next$", timeout=15)
    p.drawn()
    p.keys(ENTER)
    p.until(r"^open at .*rowlistaaa3 ")
    check(p.calls() == ["shortlista2", "rowlistaaa3"], "a video in a playlist goes on from its place; Play now: %s" % p.calls())
    drop(p, "https://youtu.be/shortaaaaa1")
    p.until(r"^open at .*shortaaaaa1 ")
    p.until("^state ended", 2, timeout=15)
    p.wait(6)
    check(p.count("^up next") == 1 and p.title() == "Fake film shortaaaaa1", "a link without a playlist ends as before")
    p.close()


def twitch(work):
    """the sign-in, the followed channels that are live, the search, and the sign-out"""
    p = Run(work, "twitch", installed=True)
    p.wait(1.5)
    p.keys(ord("Y"), then=0.5)
    check(not lines(p, "twitch.txt"), "nobody asks Twitch before the user connects")
    p.ctrl("3")  # Twitch; without a connection its first button is Connect
    check(not lines(p, "twitch.txt"), "nor before Connect")
    p.keys(ENTER, then=1.5)
    check(lines(p, "twitch.txt") == ["device"] and not lines(p, "browser.txt"), "a code, and no page opens by itself: %s" % lines(p, "twitch.txt"))
    p.keys(TAB, ENTER, TAB, ENTER, then=0.5)
    check(lines(p, "browser.txt") == ["https://www.twitch.tv/activate?public=true&device-code=ABCDEFGH"] and lines(p, "copied.txt") == ["ABCDEFGH"], "Twitch's page in the browser, the code copied")
    p.until("^twitch: 2 live$", timeout=15)
    check(lines(p, "twitch.txt") == ["device", "token", "validate", "followed"], "connected, one list: %s" % lines(p, "twitch.txt"))
    p.keys(ord("Y"), then=0.3)  # Twitch's field, as Twitch is the source
    p.type("hidden g")
    p.keys(ENTER)
    p.until("^twitch: 4 found$")
    check(lines(p, "twitch.txt")[4:] == ["categories", "channels"], "one search: %s" % lines(p, "twitch.txt")[4:])
    p.keys(DOWN, DOWN, DOWN, DOWN, RIGHT)  # game, live, its past videos, the second channel's
    p.until("^twitch: 2 found$")
    p.keys(ESC, then=0.3)
    p.keys(ENTER)
    p.until("^twitch: 2 found$", times=2)
    p.drawn()
    check(lines(p, "twitch.txt")[6:] == ["videos", "videos"], "opened, back to the same row, opened again: %s" % lines(p, "twitch.txt")[6:])
    p.keys(RIGHT, ENTER)  # cards, beside each other
    p.until(r"^open at .*twitch\.tv/videos/9002 ")
    p.wait(0.5)
    p.keys(ord("Y"), then=0.3)
    p.keys(ESC, ESC, then=0.3)  # out of the list, then out of the search
    p.keys(ord("Y"), then=0.3)
    p.keys(DOWN, DOWN, ENTER)
    p.until(r"^open at .*twitch\.tv/hidden_one ")
    p.wait(0.5)
    p.keys(ord("Y"), then=0.3)
    p.keys(*[BACK] * 8, DOWN, DOWN, ENTER)  # no words: the followed channels
    p.until(r"^open at .*twitch\.tv/liverow2 ")
    p.wait(0.5)
    check(p.title() == "Fake film liverow2", "a live channel plays: " + p.title())
    p.close()
    asked = lines(p, "pictures.txt")
    check(sorted(set(asked)) == ["https://static-cdn.jtvnw.net/cf_vods/v1-320x180.jpg", "https://static-cdn.jtvnw.net/previews-ttv/live1-320x180.jpg"] and len(asked) == 2,
          "pictures from Twitch's own server only, each once: %s" % asked)
    log = open(p.log, encoding="utf-8").read() + open(os.path.join(p.data, "log.txt"), encoding="utf-8").read()
    check("jtvnw" not in log and "evil.example" not in log, "no picture's address is in the log")
    check("hidden_name" not in log and "ABCDEFGH" not in log and "Live Row" not in log and "HIDDENTITLE" not in log and "Hidden" not in log and "hidden g" not in log.lower(), "neither name, code, list, words nor what was found is in the log")

    saved = open(os.path.join(p.data, "settings.txt"), "rb").read()
    with open(os.path.join(p.data, "settings.txt"), "w", newline="\n") as f:
        f.write("F5Low settings 1\nsource=2\ntabs=0 0 1 0\n")
    p = Run(work, "twitch_browse", clear=False, data="twitch")
    p.wait(2)
    check(len(lines(p, "twitch.txt")) == 8, "a start on Twitch's Browse asks nothing: %s" % lines(p, "twitch.txt")[8:])
    p.close()
    with open(os.path.join(p.data, "settings.txt"), "wb") as f:
        f.write(saved)

    p = Run(work, "twitch_again", clear=False, data="twitch")
    p.wait(1.5)
    check(len(lines(p, "twitch.txt")) == 8, "the next start asks nothing")
    p.ctrl("2")
    p.keys(ord("Y"), then=0.5)
    check(len(lines(p, "twitch.txt")) == 8, "nor does the search's YouTube side")
    p.ctrl("3")  # Recents: one was played
    p.wait(0.5)
    check(len(lines(p, "twitch.txt")) == 8, "nor do Twitch's Recents")
    p.other_tab()
    p.until("^twitch: 2 live$")
    p.keys(RIGHT, ENTER)  # from the tab to Sign out
    p.until("^twitch: not connected$")
    p.wait(1)
    check(lines(p, "twitch.txt")[8:] == ["validate", "followed", "revoke"] and not os.path.exists(os.path.join(p.data, "twitch.key")), "Sign out deletes the key and tells Twitch: %s" % lines(p, "twitch.txt")[8:])
    p.close()

    p = Run(work, "twitch_no", marks=["twitch-no"])
    p.wait(1.5)
    p.ctrl("3")
    p.keys(ENTER)
    p.until("^twitch: Twitch says no", timeout=15)
    p.keys(ESC, then=0.5)
    p.keys(ord("Y"), then=0.3)
    check(not os.path.exists(os.path.join(p.data, "twitch.key")) and p.process.poll() is None, "a No on Twitch connects nothing")
    p.close()


def crunchyroll(work):
    """the sign-in, the account's own list, the front page, a show, the search, and an episode: the card, and nobody is asked"""
    asked = lambda: lines(p, "crunchyroll.txt")
    def registered(name, *marks, clear=True):
        if clear:
            q = Run(work, name, installed=True)  # makes the folder; its file comes with the next start
            q.close()
            with open(os.path.join(q.data, "crunchyroll.client"), "w", newline="\n") as f:
                f.write("made-up-id\nmade-up-secret\n")
        return Run(work, name, clear=False, installed=True, marks=marks)
    def written(name):  # everything this run wrote, but the test's own file and the stand-in's notes
        text = open(p.log, encoding="utf-8").read()
        for folder, _, names in os.walk(p.data):
            for n in names:
                if n not in ("crunchyroll.client", "crunchyroll.txt", "browser.txt", "copied.txt", "pictures.txt"):
                    text += open(os.path.join(folder, n), "rb").read().decode("latin-1").replace("\0", "")
        return text
    def silent(what):
        found = [w for w in ("hidden_mail", "example.org", "hidden_name", "HIDDENTITLE", "SECRET", "CRUNCH", "made-up-", "acct-hidden", "GEP", "GSHOW", "poster.jpg", "evil.example", "lantern") if w in written(what)]
        check(not found, "no key, name, e-mail, code, word, id or address in what the player wrote: %s %s" % (what, found))

    p = Run(work, "crunchyroll_none", installed=True)
    p.wait(1.5)
    p.ctrl("4")
    p.keys(ENTER, TAB, ENTER, then=1)
    p.ctrl("1")
    check(not asked() and not lines(p, "browser.txt") and p.process.poll() is None, "without a registration there is nothing to press")
    p.close()

    p = registered("crunchyroll")
    p.wait(1.5)
    p.ctrl("4")
    p.wait(1)
    check(not asked(), "nobody asks Crunchyroll before the user signs in")
    p.keys(ENTER, then=1.5)
    check(asked() == ["code"] and not lines(p, "browser.txt"), "a code, and no page opens by itself: %s" % asked())
    p.keys(TAB, ENTER, TAB, ENTER, then=0.5)
    pages = lines(p, "browser.txt")
    check(len(pages) == 1 and pages[0].startswith("https://www.crunchyroll.com/activate") and "evil" not in pages[0] and lines(p, "copied.txt") == ["CRUNCH"],
          "Crunchyroll's own page in the browser whatever the answer names, the code copied: %s" % pages)
    p.until("^crunchyroll: 6 listed$", timeout=15)
    p.drawn()
    check(asked() == ["code", "token", "me", "profile", "history", "home_feed", "history", "GSHOW1,GSHOW2"] and p.count("^crunchyroll: 2 found$") == 1, "connected, its lists once each: %s" % asked())
    unasked = lambda n: len(asked()) == n and len(lines(p, "browser.txt")) == 1 and not p.calls() and not p.count("^open at")
    p.keys(DOWN, DOWN, DOWN, ENTER)  # Browse: the field, the buttons, the large show
    p.until("^crunchyroll: 2 found$", times=2)
    p.drawn()
    check(asked()[8:] == ["GSHOW1", "seasons", "episodes", "history"], "a show, its season, and what of it was watched: %s" % asked()[8:])
    p.keys(DOWN, ENTER)  # its second episode
    p.until("^cannot play yet: Playing Crunchyroll episodes is not set up yet")
    p.wait(0.5)
    check(unasked(12), "an episode: the card, and nobody is asked: %s" % asked()[12:])
    p.keys(ESC, then=0.5)
    p.keys(ESC, then=0.5)
    p.other_tab()  # Recents
    p.keys(DOWN, ENTER)
    p.until("^cannot play yet: Playing Crunchyroll", times=2)
    p.wait(0.5)
    check(unasked(12), "nor does one of Recents: %s" % asked()[12:])
    p.keys(ESC, then=0.5)
    p.keys(DELETE, then=0.3)
    p.other_tab()
    p.keys(DOWN, then=0.3)
    p.type("lantern")
    p.keys(ENTER)
    p.until("^crunchyroll: 1 found$")
    p.drawn()
    check(asked()[12:] == ["search"], "one search is one request: %s" % asked()[12:])
    p.close()
    check(not lines(p, "history.txt")[1:], "nothing of it is in the player's own Recents")
    key = open(os.path.join(p.data, "crunchyroll.key"), "rb").read()
    check(b"SECRET" not in key and b"hidden" not in key and "SECRET".encode("utf-16-le") not in key and len(key) < 16384, "the key is kept encrypted, %d bytes" % len(key))
    pictures = lines(p, "pictures.txt")
    check(pictures and all(a.startswith("https://static.crunchyroll.com/") for a in pictures) and len(pictures) == len(set(pictures)), "pictures from its own server only, each once: %d" % len(pictures))
    silent("crunchyroll")

    p = registered("crunchyroll", clear=False)
    p.wait(1.5)
    before = len(asked())
    check(asked()[-1] == "search", "the next start asks nothing")
    p.close()

    p = registered("crunchyroll", "crunchyroll-old", clear=False)  # the kept key ran out
    p.wait(1.5)
    p.ctrl("4")
    p.until("^crunchyroll: 6 listed$")
    check(asked()[before:before + 3] == ["me", "token", "me"] and asked()[before:].count("token") == 1, "a key that ran out is renewed once: %s" % asked()[before:])
    p.close()

    os.remove(os.path.join(p.data, "crunchyroll-old"))
    silent("crunchyroll renewed")

    open(os.path.join(p.data, "crunchyroll-old"), "w").close()
    p = registered("crunchyroll", "crunchyroll-ended", clear=False)
    before = len(asked())
    p.wait(1.5)
    p.ctrl("4")
    p.until("^crunchyroll: 6 listed$")  # the renewed key is good: no new one is needed
    check("token" not in asked()[before:], "the new key was kept: %s" % asked()[before:])
    p.until("^crunchyroll: 2 found$")
    p.close()

    p = registered("crunchyroll_ended")
    p.wait(1.5)
    p.ctrl("4")
    p.keys(ENTER)
    p.until("^crunchyroll: 6 listed$", timeout=15)
    p.close()
    p = registered("crunchyroll_ended", "crunchyroll-old", "crunchyroll-ended", clear=False)
    p.wait(1.5)
    p.ctrl("4")
    p.until("^crunchyroll: Crunchyroll ended the connection")
    p.until("^crunchyroll: not connected$")
    check(not os.path.exists(os.path.join(p.data, "crunchyroll.key")) and asked()[-2:] == ["me", "token"], "a refused renewal: signed out, no key kept, nothing more asked: %s" % asked()[-2:])
    p.close()

    # two players on one folder
    p = registered("crunchyroll_two")
    p.wait(1.5)
    p.ctrl("4")
    p.keys(ENTER)
    p.until("^crunchyroll: 6 listed$", timeout=15)
    p.close()
    p = registered("crunchyroll_two", "crunchyroll-old", clear=False)
    second = Run(work, "crunchyroll_other", clear=False, installed=True, data="crunchyroll_two")
    p.wait(1.5)
    before = len(asked())
    p.ctrl("4")
    second.ctrl("4")
    p.until("^crunchyroll: 6 listed$", timeout=15)
    second.until("^crunchyroll: 6 listed$", timeout=15)
    check(asked()[before:].count("token") == 1, "two players renew a key once: %s" % asked()[before:])
    p.close()
    second.close()

    p = registered("crunchyroll_no", "crunchyroll-no")
    p.wait(1.5)
    p.ctrl("4")
    p.keys(ENTER)
    p.until("^crunchyroll: Crunchyroll says no", timeout=15)
    p.keys(ESC, then=0.5)
    check(not os.path.exists(os.path.join(p.data, "crunchyroll.key")) and p.process.poll() is None, "a No on Crunchyroll connects nothing")
    p.close()


def pointer(work):
    """at 150 % too, a click lands on what is drawn under it: the window's pixels are the Ui's"""
    for dpi, render in ((96, "1280x720"), (144, "1920x1080")):
        p = Run(work, "pointer", ["--render-size", render], installed=True)
        p.post(DPI, dpi, then=1)
        at = lambda dp: round(dp * dpi / 96)
        for x, source in ((188, 1), (313, 2), (452, 3), (71, 0)):  # the middle of each name in the bar
            p.click(at(x), at(84), then=0.8)
            said = open(os.path.join(p.data, "settings.txt"), encoding="utf-8").read()
            check("source=%d\n" % source in said.replace("\r", ""), "%d dpi: a click on source %d picks it" % (dpi, source))
        p.close()


def pictures(work):
    """a front page of a thousand cards with a large picture each: only those near the screen are fetched, and the memory for them has an end"""
    q = Run(work, "pictures", installed=True)
    q.close()
    with open(os.path.join(q.data, "crunchyroll.client"), "w", newline="\n") as f:
        f.write("made-up-id\nmade-up-secret\n")
    p = Run(work, "pictures", clear=False, installed=True, marks=["many-pictures"])
    asked = lambda: [int(re.search(r"(\d+)\.jpg", a)[1]) for a in lines(p, "pictures.txt") if re.search(r"/\d+\.jpg", a)]
    def settled():
        last, same = -1, 0
        while same < 6:
            p.wait(0.5)
            same = same + 1 if len(asked()) == last else 0
            last = len(asked())
        return used(p).private / 2**20
    p.wait(1.5)
    p.ctrl("4")
    p.wait(1)
    before = used(p).private / 2**20
    p.keys(ENTER)
    p.until("^crunchyroll: 1000 listed$", timeout=20)
    first = settled()
    top = asked()
    check(top and max(top) < 250, "the pictures near the top only: %d, the last %s" % (len(top), max(top or [-1])))
    most = first
    for k in range(38):
        p.keys(DOWN, then=0.4)
        most = max(most, used(p).private / 2**20)
    last = settled()
    check(max(asked()) > 900, "further down, those there: up to %d" % max(asked()))
    print("  private bytes: %.0f MB before, %.0f with the first page, at most %.0f on the way, %.0f at the end" % (before, first, most, last))
    # 64 MB of pictures, the same of textures, what brings them to the card, and some room for the driver
    check(max(first, most, last) < before + 400 and last < before + 260, "the memory has an end")
    p.close()


def recents(work):
    """what was played of YouTube and Twitch: kept, continued, removed, cleared; and a file that means no good"""
    entries = lambda: [r.split("\t") for r in lines(p, "history.txt")[1:]]
    CHANNEL = "UCaaaaaaaaaaaaaaaaaaaaaa"
    p = Run(work, "recents", installed=True)
    p.wait(1.5)
    drop(p, "https://www.twitch.tv/livechan")
    p.until(r"^open at .*livechan ")
    p.wait(0.5)
    drop(p, "https://youtu.be/shortfilm01")
    p.until(r"^open at .*shortfilm01 ")
    p.until("^state ended")
    p.wait(1)
    drop(p, "https://youtu.be/abcdefghij1?t=5&feature=TRACKED")
    p.until(r"^open at .*abcdefghij1 ")
    p.wait(1)
    p.keys(RIGHT, RIGHT, then=1)
    p.keys(BACK, then=0.8)
    p.close()
    kept = entries()
    check([e[0] for e in kept] == [WATCH + "abcdefghij1", WATCH + "shortfilm01", "https://www.twitch.tv/livechan"], "kept, the newest first, as the player writes a link: %s" % kept)
    check(58 < float(kept[0][1]) < 75 and kept[0][2].startswith("600") and kept[0][5:8] == ["Fake film abcdefghij1", "Fake channel", CHANNEL], "its place, length, title and channel: %s" % kept[0])

    p = Run(work, "recents_again", clear=False, data="recents")
    asked = len(p.calls())
    p.wait(1.5)
    p.ctrl("3")
    p.wait(0.5)
    p.ctrl("2")
    p.wait(1)
    check(len(p.calls()) == asked and not p.count("^resolve|^link ") and not lines(p, "twitch.txt"), "showing them asks nobody")
    p.keys(ENTER)
    p.until(r"^open at .*abcdefghij1 ")
    check(58 < p.opened()[-1][0] < 75, "it goes on where it was: %s" % p.opened())
    p.wait(1)
    p.keys(BACK, then=0.8)
    p.ctrl("2")
    p.keys(DELETE, then=0.5)
    check([e[0] for e in entries()] == [WATCH + "shortfilm01", "https://www.twitch.tv/livechan"], "Delete removes the card in focus: %s" % entries())
    p.keys(DOWN, ENTER, then=0.4)  # Clear this list
    p.keys(ESC, then=0.4)
    check(len(entries()) == 2, "it asks first")
    p.keys(ENTER, then=0.4)
    p.yes()
    p.wait(0.4)
    check([e[0] for e in entries()] == ["https://www.twitch.tv/livechan"], "Clear takes YouTube's only: %s" % entries())
    p.close()

    good = WATCH + "goodfilm001\t100\t600\t\t\tA good one\tFake channel\t" + CHANNEL
    bad = ["", "\t\t\t\t", "BADLINE", WATCH + "badfilmaaa1\tnan\t600\t\t\tBADTITLE", WATCH + "badfilmaaa2\t-5\t600\t\t\tBADTITLE", WATCH + "badfilmaaa3&list=x\t5\t600\t\t\tBADTITLE",
           "http://www.youtube.com/watch?v=badfilmaaa4\t5\t600\t\t\tBADTITLE", "https://rr1---sn-x.googlevideo.example/videoplayback?sig=BADKEY\t5\t600\t\t\tBADTITLE",
           "C:\\BADFILE.mkv\t5\t600\t\t\tBADTITLE", "javascript:BADTITLE\t0\t0\t\t", "https://evil.example/BADTITLE\t5\t600\t\t", "https://www.twitch.tv/../BADTITLE\t0\t0\t\t",
           WATCH + "badfilmaaa5" + "A" * 40000 + "\t5\t600\t\t\tBADTITLE"]
    odd = "https://www.twitch.tv/oddchannel\t0\t0\t\t..\\..\\BADFILE.thumb\t<button id=\"evil\" data-cmd=\"close\">{{x}}</button>\u202e\x07" + "B" * 5000 + "\tx\tUC\"><b>"
    def hostile(name, content):
        q = Run(work, name, clear=True, installed=True)  # makes the folder; its file comes with the next start
        q.close()
        open(os.path.join(q.data, "history.txt"), "wb").write(content)
        return Run(work, name, clear=False, installed=True)
    p = hostile("recents_hostile", ("F5Low history 1\n" + "\n".join(bad + [good, odd] + [good.replace("goodfilm001", "film%07d" % k) for k in range(3000)])).encode("utf-8") + b"\n\xff\xfe\x00\x80")
    p.wait(1.5)
    p.ctrl("3")
    p.wait(0.5)
    p.ctrl("2")
    p.wait(0.5)
    p.keys(ENTER)
    p.until(r"^open at .*goodfilm001 ")
    check(95 < p.opened()[-1][0] < 105, "what is right in it is used: %s" % p.opened())
    p.wait(0.5)
    p.keys(BACK, then=0.8)
    p.close()
    kept, text = entries(), open(os.path.join(p.data, "history.txt"), encoding="utf-8").read()
    check(len([e for e in kept if e[0].startswith(WATCH)]) == 12 and len(kept) == 13 and "badfilm" not in text and not re.search("BAD", text), "the rest is gone, twelve of a source stay: %d" % len(kept))
    check(max(len(l) for l in text.splitlines()) < 4000 and "\u202e" not in text and "\x07" not in text, "and no text is long or holds what cannot be seen")
    log = open(p.log, encoding="utf-8").read() + open(os.path.join(p.data, "log.txt"), encoding="utf-8").read()
    check("BAD" not in log and "A good one" not in log and "history" not in log and "evil" not in log, "nothing of it is in the log")
    for name, content in (("recents_binary", bytes(range(256)) * 9000), ("recents_empty", b""), ("recents_other", b"F5Low history 99\n" + good.encode() + b"\n")):
        p = hostile(name, content)
        p.wait(1)
        p.ctrl("2")
        p.keys(ENTER, then=0.5)
        check(p.process.poll() is None and not p.count("^open at|^resolve"), "a file that is none of ours: an empty list, " + name)
        p.close()


def apart(work):
    """one source's list, folder and sentence is not another's; and a folder that is not on this PC is left alone"""
    films = os.path.join(work, "apart_films")
    os.makedirs(films, exist_ok=True)
    for name in ("one.mkv", "two.mkv", "broken.mkv"):
        open(os.path.join(films, name), "w").close()
    path = lambda name: os.path.join(films, name)
    local = lambda: [r.split("\t")[0] for r in lines(p, "recent.txt")[1:]]
    others = lambda: [r.split("\t")[0] for r in lines(p, "history.txt")[1:]]
    folders = lambda: lines(p, "folders.txt")[1:]

    p = Run(work, "apart", installed=True)
    p.wait(1.5)
    drop(p, path("broken.mkv"))
    p.wait(0.5)
    check(p.count("^open at .*broken") == 1 and not folders(), "a file that did not open leaves no folder behind: %s" % folders())
    drop(p, path("one.mkv"))
    p.wait(1)
    check(folders() == [films], "one that shows a picture does: %s" % folders())
    drop(p, "https://youtu.be/abcdefghij1")
    p.until(r"^open at .*abcdefghij1")
    p.wait(1)
    p.keys(BACK, then=0.8)
    check(local() == [path("one.mkv")] and others() == [WATCH + "abcdefghij1"], "one of each: %s %s" % (local(), others()))

    p.ctrl("2")
    p.keys(DOWN, ENTER, then=0.4)  # YouTube: Clear this list
    p.clipboard("https://youtu.be/bbbbbbbbbb2")
    p.ctrl("V")
    p.yes()
    p.wait(0.5)
    check(local() == [path("one.mkv")] and not others(), "a link pasted under the question changes nothing: YouTube's list is cleared: %s %s" % (local(), others()))

    # another player on the same folder added to Local's list meanwhile
    drop(p, "https://youtu.be/abcdefghij3")
    p.until(r"^open at .*abcdefghij3")
    p.wait(1)
    p.keys(BACK, then=0.8)
    with open(os.path.join(p.data, "recent.txt"), "a", encoding="utf-8", newline="\n") as f:
        f.write(path("two.mkv") + "\t10\t600\t\t\n")
    p.ctrl("2")
    p.keys(DELETE, then=0.5)
    check(not others() and local() == [path("one.mkv"), path("two.mkv")], "removing one of YouTube's writes YouTube's file only: %s %s" % (others(), local()))

    # a sentence about a link stays where the link was typed
    edits = lambda: p.count("^command 36 ")
    p.ctrl("1")
    p.other_tab()  # Browse
    p.keys(DOWN, DOWN, RIGHT, then=0.2)
    p.ctrl("V")  # into the box
    p.wait(0.3)
    p.ctrl("A")
    p.type("ftp://example.org/x")
    p.keys(ENTER, then=0.5)
    said = p.count("^refused ")
    p.ctrl("2")
    p.other_tab()  # YouTube, Browse: the field
    p.keys(ord("Y"), then=0.3)
    before = edits()
    p.type("a")
    check(said == 1 and edits() == before, "it is gone on YouTube: refused %d, %d of the field's changes were about it" % (said, edits() - before))
    p.close()

    # the folder is open: away and back the focus stays on the tab
    with open(os.path.join(p.data, "settings.txt"), "w", newline="\n") as f:
        f.write("F5Low settings 1\nsource=0\ntabs=1 0 0 0\n")
    p = Run(work, "apart_folder", clear=False, installed=True, data="apart")
    p.wait(1.5)
    p.keys(TAB, TAB, TAB, TAB, TAB, TAB, TAB, ENTER, then=0.8)
    check(p.count("^command 54 ") == 1, "the folder opens")
    for k in range(20):
        p.post(TEST_KEY, TAB, 1, 0.1 + k * 0.001)  # at another point of the frame each time
        p.post(TEST_KEY, TAB, 1, 0.12)
        p.keys(ENTER, then=0.1)
        if p.count("^command 56 "):
            break
    check(not p.count("^command 56 ") and not p.count("^open at"), "back on the tab nothing jumps to a file")
    p.close()

    # a folder on a share: by name, and nobody goes there before the user does. localhost: this computer's own
    q = Run(work, "apart_share", installed=True)
    q.close()
    with open(os.path.join(q.data, "folders.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("F5Low folders 1\n\\\\localhost\\f5p-no-such-share\n" + films + "\n")
    with open(os.path.join(q.data, "settings.txt"), "w", newline="\n") as f:
        f.write("F5Low settings 1\nsource=0\ntabs=1 0 0 0\n")
    p = Run(work, "apart_share", clear=False, installed=True)
    p.wait(2)
    check(p.count("^folders read by themselves: 1 of 2$") == 1 and not p.count("^folder read$"), "a share is not looked at by itself: %s" % [e for e in p.events() if "folder" in e])
    p.keys(TAB, TAB, TAB, TAB, TAB, TAB, TAB, ENTER, then=1)  # the first folder
    check(p.count("^folder read$") == 1, "it is when the user opens it")
    p.close()


def browse(work):
    """YouTube's Browse on Home: nobody is asked for anything before the user acts, and a channel costs one request"""
    CHANNEL = "UCaaaaaaaaaaaaaaaaaaaaaa"
    p = Run(work, "browse", installed=True)
    p.close()
    with open(os.path.join(p.data, "history.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("F5Low history 1\n")
        for film, name, channel in (("aaaaaaaaaa1", "HIDDENCHANNEL", CHANNEL), ("aaaaaaaaaa2", "HIDDENCHANNEL", CHANNEL), ("aaaaaaaaaa3", "No list", "UCnolistaaaaaaaaaaaaaaaa")):
            f.write("%s%s\t10\t600\t\t\tHIDDENTITLE\t%s\t%s\n" % (WATCH, film, name, channel))
    p = Run(work, "browse", clear=False, installed=True)
    p.wait(1.5)
    nothing = lambda: not lines(p, "lists.txt") and not lines(p, "pictures.txt") and not p.calls() and not lines(p, "twitch.txt") and not lines(p, "browser.txt")
    p.ctrl("2")
    p.wait(0.5)
    p.other_tab()  # Browse
    p.wait(1.5)
    check(nothing(), "YouTube's Recents and Browse ask nobody")
    p.ctrl("3")
    p.wait(0.5)
    p.ctrl("2")
    p.keys(ord("Y"), then=0.3)
    p.type("words")
    p.wait(1)
    check(nothing(), "nor do Twitch's side and typing")
    p.ctrl("A")
    p.keys(BACK, DOWN, ENTER)  # the first channel
    p.until("^listed 8$")
    p.wait(0.5)
    check(lines(p, "lists.txt") == ["c" + CHANNEL], "a channel costs one request, and two videos make one channel: %s" % lines(p, "lists.txt"))
    asked = lines(p, "pictures.txt")
    check(len(asked) == 8 and len(set(asked)) == 8 and all(a.startswith(WATCH) for a in asked), "and its rows' pictures, once each: %d" % len(asked))
    p.keys(ESC, then=0.5)
    p.keys(ENTER, then=1.5)  # the same channel has the focus again
    check(lines(p, "lists.txt") == ["c" + CHANNEL] and len(lines(p, "pictures.txt")) == 8, "opened again: from memory: %s" % lines(p, "lists.txt"))
    p.keys(ESC, then=0.5)
    p.keys(RIGHT, ENTER)
    p.until("^listed 0: YouTube did not answer")
    p.wait(2)
    check(len(lines(p, "lists.txt")) == 2, "a failed list is not asked for again by itself")
    p.keys(TAB, ENTER)  # Try again
    p.until("^listed 0: YouTube did not answer", 2)
    check(len(lines(p, "lists.txt")) == 3, "Try again asks once: %s" % lines(p, "lists.txt"))
    p.keys(ord("Y"), then=0.5)  # out of the list, to the field
    p.type("cats")
    p.keys(ENTER)
    p.until("^listed 8$", 2)  # the list from memory is not in the log
    p.drawn()
    p.keys(DOWN, ENTER)
    p.until(r"^open at .*rowaaaaaaa1 ")
    check(lines(p, "lists.txt")[3:] == ["scats"], "a search is one request and its first card plays: %s" % lines(p, "lists.txt")[3:])
    p.close()
    log = open(p.log, encoding="utf-8").read() + open(os.path.join(p.data, "log.txt"), encoding="utf-8").read()
    check("HIDDEN" not in log and "cats" not in log and CHANNEL not in log, "neither names, words nor channels are in the log")

    p = Run(work, "browse_link", installed=True)
    p.wait(1.5)
    p.ctrl("2")
    p.type("youtu.be/abcdefghij1")
    p.keys(ENTER)
    p.until(r"^open at .*abcdefghij1 ")
    check(not lines(p, "lists.txt"), "a link in the field plays, it is not searched for")
    p.close()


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
    check(len(logs) >= 8 and os.path.exists(os.path.join(work, "data_lost", "history.txt")), "the runs before this one are there (%d logs)" % len(logs))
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
        picture(p, "home_installed")
        p.ctrl("2")
        picture(p, "home_recent")
        p.close()

        p = start("fail", marks=["fail-install"])
        drop(p, "https://youtu.be/abcdefghij1")
        p.yes()
        p.until("^link failed")
        picture(p, "install_failed")
        p.close()

        p = start("slow", installed=True, marks=["slow-install"])
        p.keys(*[TAB] * 9)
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
