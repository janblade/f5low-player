# Drives f5player_fake in a test window: small, at the bottom of the window order, never activated, input by posted
# messages to that window only. Everything it writes goes to the work folder.
#   python tests/player_run.py <work folder> smoke | pace | input | shots | resize | removed | memory
import atexit, collections, itertools, ctypes, ctypes.wintypes as w, os, re, shutil, statistics, struct, subprocess, sys, time, zlib

user = ctypes.windll.user32
user.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
user.GetForegroundWindow.restype = w.HWND
user.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.environ.get("F5P_EXE") or os.path.join(ROOT, "build", "f5player_fake.exe")
CLOSE, SIZE_NOW, KEYDOWN, MOVE, LDOWN, LUP, APPCOMMAND, DPI, SHOT = 0x10, 0, 0x100, 0x200, 0x201, 0x202, 0x319, 0x8064, 0x8065


class Player:
    def __init__(self, work, name, args, stderr=None):
        self.work = work
        self.log = os.path.join(work, name + ".log")
        self.shots = os.path.join(work, name)
        os.makedirs(self.shots, exist_ok=True)
        for old in os.listdir(self.shots):
            os.remove(os.path.join(self.shots, old))
        self.stolen = 0
        self.process = subprocess.Popen([EXE, "--test-window", "--data", os.path.join(work, "data"), "--log", self.log,
                                         "--shots", self.shots] + args, cwd=work, stderr=stderr)
        self.window = None
        atexit.register(lambda: self.process.poll() is None and self.process.kill())
        for _ in range(400):
            time.sleep(0.05)
            self.window = self._find()
            assert self.process.poll() is None, "the player ended at start: 0x%X" % (self.process.returncode & 0xFFFFFFFF)
            if self.window:
                break
        assert self.window, "no window"

    def _find(self):
        found = []

        def each(hwnd, _):
            pid = w.DWORD()
            user.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
            name = ctypes.create_unicode_buffer(64)
            user.GetClassNameW(hwnd, name, 64)
            if pid.value == self.process.pid and name.value == "F5LowPlayer":
                found.append(hwnd)
            return True

        user.EnumWindows(ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)(each), 0)
        return found[0] if found else None

    def wait(self, seconds):
        end = time.time() + seconds
        while time.time() < end:
            self.stolen += user.GetForegroundWindow() == self.window
            assert self.process.poll() is None, "the player ended: 0x%X" % (self.process.returncode & 0xFFFFFFFF)
            time.sleep(min(0.1, max(0, end - time.time())))

    def post(self, message, wparam=0, lparam=0, then=0.15):
        user.PostMessageW(self.window, message, wparam, lparam)
        self.wait(then)

    def key(self, code, then=0.3):
        self.post(KEYDOWN, code, 0, then)

    def click(self, x, y, then=0.3):
        at = (y << 16) | (x & 0xFFFF)
        self.post(MOVE, 0, at, 0.05)
        self.post(LDOWN, 1, at, 0.05)
        self.post(LUP, 0, at, then)

    def size(self, width, height, then=0.4):  # the window's size in pixels; no activation, no change of order
        user.SetWindowPos(self.window, None, 0, 0, width, height, 0x0002 | 0x0004 | 0x0010)
        self.wait(then)

    def close(self):
        user.PostMessageW(self.window, CLOSE, 0, 0)
        code = self.process.wait(20)
        assert code == 0, "exit code %d" % code
        assert not self.stolen, "the test window took the foreground"
        return Log(self.log)


class Log:
    def __init__(self, path):
        self.events, self.presents, self.summary = [], [], ""
        for line in open(path, encoding="utf-8", errors="replace").read().splitlines():
            f = line.split("\t")
            if f[0] == "E":
                self.events.append((float(f[1]), f[2]))
            elif f[0] == "S":
                self.summary = f[1]
            elif f[0] == "P":
                n = lambda s: None if s == "-" else float(s)
                self.presents.append(dict(id=int(f[1]), t=float(f[2]), number=int(f[3]), source=f[4] == "1",
                                          playing=f[5] == "1", media=float(f[6]), intended=float(f[7]), shown=n(f[8]),
                                          error=n(f[9]), late=n(f[10]), gap=n(f[11]), sync=n(f[12]), cpu=float(f[13]),
                                          gpu=float(f[14])))

    def has(self, text):
        return any(text in e for _, e in self.events)

    def report(self, fps, multiplier, skip=2.0):
        """the steady part: repeats and skips against the ideal pattern of fps*multiplier pictures on the screen's vblanks.
        A vblank is the one the screen reports; with a covered window there are no reports and the intended one stands in"""
        p = [r for r in self.presents if r["playing"] and r["number"]]
        p = [r for r in p if r["t"] > p[0]["t"] + skip]
        hz = float(self.summary.split("refresh ")[1].split(" Hz")[0])
        seen = [r for r in p if r["shown"]]
        real = len(seen) > 0.9 * len(p)
        at = [(r["shown"] if real else round((r["intended"] - p[0]["intended"]) * hz), r["number"]) for r in (seen if real else p)]
        vblanks, missed = [], 0
        for (a, number), (b, _) in zip(at, at[1:]):
            vblanks += [number] * max(int(b - a), 0)
            missed += max(int(b - a) - 1, 0)
        holds = collections.Counter(len(list(g)) for _, g in itertools.groupby(vblanks))
        numbers = sorted(set(vblanks))
        skipped = (numbers[-1] - numbers[0] + 1) - len(numbers)
        ratio = hz / (fps * multiplier)
        low = int(ratio + 1e-6)
        ideal = {low} if abs(ratio - round(ratio)) < 0.01 else {low, low + 1}
        print("  %d presents (%d with screen times: %s), refresh %.3f Hz" %
              (len(p), len(seen), "from the screen" if real else "vblanks from the intended times", hz))
        print("  vblanks a picture was held: %s; ideal for %g x%d: %s; held otherwise: %d" %
              (dict(sorted(holds.items())), fps, multiplier, sorted(ideal), sum(v for k, v in holds.items() if k not in ideal)))
        print("  pictures skipped: %d of %d; vblanks without a new present: %d" % (skipped, len(numbers), missed))
        steps = [(b["t"] - a["t"]) * 1000 for a, b in zip(p, p[1:])]
        print("  present to present, ms: mean %.3f max %.3f; over 1.5 vblanks: %d" %
              (statistics.mean(steps), max(steps), sum(s > 1500 / hz for s in steps)))
        stat = lambda v: (statistics.mean(v), sorted(v)[int(len(v) * .99)], max(v))
        if real:
            print("  intended vs real screen time, ms: mean %.3f p99 %.3f max %.3f; late: %d" %
                  (stat([abs(r["error"]) for r in seen]) + (sum(r["late"] > 0 for r in seen),)))
            av = [r["sync"] for r in seen]
        else:
            av = [(r["media"] - r["intended"] - (p[0]["media"] - p[0]["intended"])) * 1000 for r in p]
        print("  picture time - clock when on screen%s, ms: mean %.2f min %.2f max %.2f" %
              ("" if real else " (intended, drift from the start)", statistics.mean(av), min(av), max(av)))
        print("  cpu ms per present: mean %.3f p99 %.3f max %.3f" % stat([r["cpu"] for r in p]))
        print("  gpu ms per present: mean %.3f p99 %.3f max %.3f" % stat([r["gpu"] for r in p]))


def png(raw, out):
    data = open(raw, "rb").read()
    head, pixels = data.split(b"\n", 1)
    width, height = map(int, head.split())
    rows = b"".join(b"\0" + pixels[y * width * 4:(y + 1) * width * 4] for y in range(height))
    chunk = lambda kind, body: struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    open(out, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
                          chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))
    os.remove(raw)
    return width, height


def smoke(work):
    p = Player(work, "smoke", ["--debug-layer", "fake:fps=24,size=1280x720,dur=600"])
    p.wait(8)
    log = p.close()
    print("\n".join("  %.2f %s" % e for e in log.events))
    print(log.summary)
    log.report(24, 2)


def pace(work):
    """pace <fps> <multiplier expected on this screen> [seconds]"""
    fps, multiplier = int(sys.argv[3]), int(sys.argv[4])
    p = Player(work, "pace%d" % fps, ["fake:fps=%d,size=1280x720,dur=600" % fps])
    p.wait(float(sys.argv[5]) if len(sys.argv) > 5 else 58)
    log = p.close()
    print(log.summary)
    log.report(fps, multiplier)


def pictures(p):
    for name in sorted(os.listdir(p.shots)):
        if name.endswith(".rgba"):
            png(os.path.join(p.shots, name), os.path.join(p.shots, name[:-5] + ".png"))


def commands(log):
    """by their names in src/ui/Ui.h, which the log has as numbers"""
    header = open(os.path.join(ROOT, "src", "ui", "Ui.h"), encoding="utf-8").read()
    body = re.sub(r"//[^\n]*", "", header[header.index("struct UiCommand"):].split("enum Type", 1)[1].split("}", 1)[0])
    names = re.findall(r"\w+", body)
    return [(names[int(e.split()[1])], float(e.split()[2])) for _, e in log.events if e.startswith("command ")]


def drop(p, path):
    """WM_DROPFILES as the shell sends it; Windows copies the block to the other process"""
    k = ctypes.windll.kernel32
    k.GlobalAlloc.restype = k.GlobalLock.restype = ctypes.c_void_p
    k.GlobalLock.argtypes = k.GlobalUnlock.argtypes = [ctypes.c_void_p]
    data = struct.pack("<IiiII", 20, 0, 0, 0, 1) + (path + "\0\0").encode("utf-16-le")
    memory = k.GlobalAlloc(0x42, len(data))
    ctypes.memmove(k.GlobalLock(memory), data, len(data))
    k.GlobalUnlock(memory)
    p.post(0x233, memory, 0, 1.0)


def client(p):
    r = w.RECT()
    user.GetClientRect(p.window, ctypes.byref(r))
    return r.right, r.bottom


def check(ok, what):
    print("  %s %s" % ("ok  " if ok else "FAIL", what))
    check.failed += not ok


check.failed = 0


def input(work):
    shutil.rmtree(os.path.join(work, "data"), ignore_errors=True)
    film = "fake:fps=24,size=1280x720,dur=600"
    p = Player(work, "input", ["--debug-layer", film])
    p.wait(2)
    width, height = client(p)
    p.key(0x20)  # space
    p.wait(6)
    p.post(SHOT, then=0.5)  # paused: a shot redraws once
    p.key(0x20)
    p.key(0x27)  # right: +30
    p.key(0x27)
    p.key(0x27)
    p.key(0x25)  # left: -10
    p.key(0x26)  # up
    p.key(0x4D)  # M
    p.key(0x4D)
    p.key(0xDD)  # ]
    p.key(0xDB)  # [
    p.key(0x47)  # G: panel
    p.post(SHOT, then=0.5)
    p.key(0x1B)
    p.key(0x46)  # F
    p.key(0x1B)
    p.click(width // 2, height // 3, 0.05)  # double click: full screen, and play state back as it was
    p.click(width // 2, height // 3, 0.5)
    p.key(0x1B)
    p.key(0x4F)  # O
    p.post(APPCOMMAND, 0, 14 << 16, 0.4)  # media play / pause
    p.post(APPCOMMAND, 0, 14 << 16, 0.4)
    p.wait(4)
    p.click(width // 2, 200, 0.2)  # wake the controls (a click on the video: pause)
    p.click(width // 2, 200, 0.8)
    p.key(0x1B)  # those two were a double click: out of full screen, or the button would only leave it
    dp = user.GetDpiForWindow(p.window) / 96  # the buttons are 48 dp: close, maximise, minimise from the right
    p.click(width - int(72 * dp), int(24 * dp))  # maximise button
    p.click(width - int(120 * dp), int(24 * dp), 1.0)  # minimise button
    check(user.IsIconic(p.window), "the minimise button minimises")
    p.wait(1.5)
    user.ShowWindow(p.window, 4)  # SW_SHOWNOACTIVATE
    user.SetWindowPos(p.window, 1, 0, 0, 0, 0, 0x0001 | 0x0002 | 0x0010)
    p.wait(1.5)
    other = os.path.join(work, "\u0105\u010d\u0119 \u65e5\u672c \u00e9 " + "long" * 20 + ".mkv")
    drop(p, other)
    p.key(0x08)  # back to Home
    p.post(SHOT, then=0.8)
    p.key(0x08)
    log = p.close()
    pictures(p)
    done = commands(log)
    kinds = collections.Counter(k for k, _ in done)
    seeks = [round(v) for k, v in done if k == "Seek"]
    check(kinds["Pause"] >= 2 and kinds["Play"] >= 2, "space pauses and plays (%d pauses, %d plays)" % (kinds["Pause"], kinds["Play"]))
    check(len(seeks) == 4 and seeks[1] - seeks[0] in range(29, 33) and seeks[3] < seeks[2], "left / right seek: %s" % seeks)
    check(kinds["SetVolume"] == 1 and kinds["SetMuted"] == 2 and kinds["SetSpeed"] == 2, "volume, mute, speed")
    check(kinds["SetFullscreen"] >= 4, "F, Esc and double click go full screen and back (%d)" % kinds["SetFullscreen"])
    check(kinds["OpenFileDialog"] == 1 and log.has("open dialog"), "O asks for a file")
    check(kinds["ToggleMaximise"] == 1 and log.has("maximise"), "the maximise button")
    check(kinds["Minimise"] == 1 and log.has("hidden"), "minimised: nothing is drawn")
    check(log.has("open at 0.000000 " + os.path.splitext(os.path.basename(other))[0]), "a dropped file with a long name in several scripts opens")
    check(kinds["GoHome"] == 1, "Backspace goes home")
    # the first pause lasts 6 s; input keeps it drawing for 4.5 s of them, however fast the screen is
    pause = next(t for t, e in log.events if e.startswith("command 1 "))
    shot = next(t for t, e in log.events if e == "shot" and t > pause)
    still = [r for r in log.presents if pause + 5 < r["t"] < shot - 0.1]
    check(shot - pause > 5.5 and not still, "paused and still: nothing is presented (%d presents)" % len(still))
    print(log.summary)
    recent = open(os.path.join(work, "data", "recent.txt"), encoding="utf-8").read().splitlines()
    check(len(recent) == 3 and recent[1].startswith(other) and recent[2].startswith(film), "recent files, newest first")
    left = float(recent[2].split("\t")[1])
    check(left > 30, "the place in the first film is kept: %.1f s" % left)
    check(len([f for f in os.listdir(os.path.join(work, "data")) if f.endswith(".thumb")]) == 2, "two thumbnails")

    p = Player(work, "resume", [film])
    p.wait(2)
    log = p.close()
    at = [float(e.split()[2]) for _, e in log.events if e.startswith("open at ")]
    check(at and abs(at[0] - left) < 0.01, "the film goes on where it was left: %s" % at)

    for name, garbage in (("settings.txt", b"\x00\xff nonsense"), ("recent.txt", b"F5Low recent 1\n\xff\xfe\t\t\n" * 50)):
        open(os.path.join(work, "data", name), "wb").write(garbage)
    p = Player(work, "garbage", [])
    p.wait(2)
    p.post(SHOT, then=0.5)
    log = p.close()
    pictures(p)
    check(open(os.path.join(work, "data", "settings.txt"), "rb").read().startswith(b"F5Low settings 1"), "broken files: a fresh start")
    print("input: %d failed" % check.failed)


def shots(work):
    film = "fake:fps=24,size=1280x720,dur=600"
    for name, dpi, render in (("shots100", 96, "1280x720"), ("shots150", 144, "1920x1080")):
        shutil.rmtree(os.path.join(work, "data"), ignore_errors=True)
        p = Player(work, name, ["--debug-layer", "--render-size", render, film])
        if dpi != 96:
            p.post(DPI, dpi)
        p.wait(2)
        p.post(SHOT, then=0.5)  # playing
        p.key(0x47)
        p.post(SHOT, then=0.5)  # the panel
        p.key(0x1B)
        p.key(0x27)
        p.key(0x27)
        p.key(0x08)
        p.post(0x8066, 9, 1, 0.3)  # Ctrl+Tab: from Browse, where an empty list opens, to Recents
        p.post(SHOT, then=0.8)  # Home with a recent file
        drop(p, os.path.join(work, "broken file.mkv"))
        p.wait(0.5)
        p.post(SHOT, then=0.5)  # the error card
        drop(p, "fake:size=720x576,par=1.42222,fps=25")  # an anamorphic file; the path is taken as it is
        p.wait(4.5)
        p.post(SHOT, then=0.5)  # controls hidden
        p.close()
        pictures(p)
    for name, film in (("turned", "fake:size=640x360,rot=90,fps=30"), ("reduced", "fake:size=3840x2160,fps=24")):
        p = Player(work, name, ["--debug-layer", "--render-size", "1280x720", film])
        p.wait(4.5)
        p.post(SHOT, then=0.5)
        log = p.close()
        pictures(p)
        print(name, log.summary)
        log.report(30 if name == "turned" else 24, 2)


def resize(work):
    """sizes and DPI changing while it plays, under the debug layer"""
    p = Player(work, "resize", ["--debug-layer", "fake:fps=24,size=1280x720,dur=600"])
    p.wait(2)
    for k in range(120):
        p.size(700 + (k * 37) % 600, 420 + (k * 23) % 300, 0.08)
    for dpi in (144, 96, 120, 192, 96):
        p.post(DPI, dpi, then=1.0)
    for _ in range(4):
        p.key(0x46, 0.4)
    p.size(960, 540, 3)
    log = p.close()
    print(log.summary)
    check(sum(1 for _, e in log.events if e.startswith("buffers ")) > 100, "the buffers follow the window")
    check("debug errors 0" in log.summary, "no D3D12 debug errors")
    check(not log.has("fatal"), "no failure")
    log.report(24, 2)


def removed(work):
    p = Player(work, "removed", ["--debug-layer", "--remove-device-after", "3", "fake:fps=24"])
    p.wait(6)
    text = []

    def each(hwnd, _):
        buf = ctypes.create_unicode_buffer(300)
        user.GetWindowTextW(hwnd, buf, 300)
        text.append(buf.value)
        return True

    user.EnumChildWindows(p.window, ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)(each), 0)
    log = p.close()
    print(log.summary)
    check(log.has("fatal") and any("graphics card stopped" in t for t in text), "device removed: said in the window: %s" % text)


def label(p):
    text = []

    def each(hwnd, _):
        buf = ctypes.create_unicode_buffer(300)
        user.GetWindowTextW(hwnd, buf, 300)
        text.append(buf.value)
        return True

    user.EnumChildWindows(p.window, ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)(each), 0)
    return text


def cards(work):
    """what the player does on a computer that cannot do what it offers"""
    p = Player(work, "nocard", ["--adapter", "99", "fake:fps=24"])
    p.wait(1.5)
    said = label(p)
    p.close()
    check(any("needs a graphics card with Direct3D 12" in t for t in said), "no usable card: said in the window: %s" % said)

    p = Player(work, "gives", ["fake:fps=24,gives=1.5"])
    p.wait(5)
    log = p.close()
    notices = [e for _, e in log.events if e.startswith("notice ")]
    print("\n".join("  " + n for n in notices))
    check(len(notices) == 2 and "Now using FSR." in notices[0] and "Frame generation is off." in notices[1], "the next generator, then none")
    check([e.split(" neural")[0] for _, e in log.events if e.startswith("apply")][-1] == "apply generator 0 x1", "off at the end")

    trouble = os.path.join(work, "data", "trouble.txt")
    check(not os.path.exists(trouble), "nothing noted after a normal end")
    p = Player(work, "dies", ["fake:fps=24,dies=1"])
    check(p.process.wait(10) == 99, "the first generator ends the player")
    p = Player(work, "after", ["fake:fps=24,dies=1"])
    p.wait(3)
    log = p.close()
    check(log.has("ended while starting tensor") and log.has("The player closed last time while starting XeFG Tensor"), "said at the next start")
    check(not log.has("apply generator 0 x6") and log.has("apply generator 1 x2"), "and another one is used")
    p = Player(work, "later", ["fake:fps=24,dies=1"])
    p.wait(2)
    log = p.close()
    check(not log.has("notice") and log.has("apply generator 1 x2"), "the start after that: not told again, still not used")
    os.remove(trouble)


def covered(work):
    p = Player(work, "covered", ["--cover-check", "fake:fps=24"])
    p.wait(8)
    log = p.close()
    print("\n".join("  %.2f %s" % e for e in log.events))
    print(log.summary)


def timing(work):
    """CPU and GPU time per vblank drawing at 2560x1440 (stretched into the small window)"""
    for name, film, panel in (("enlarged", "fake:fps=24,size=1280x720", False), ("panel", "fake:fps=24,size=1280x720", True),
                              ("asis", "fake:fps=30,size=2560x1440", False)):
        p = Player(work, name, ["--render-size", "2560x1440", film])
        p.wait(2)
        if panel:
            p.key(0x47)
        p.wait(12)
        log = p.close()
        print(name, log.summary)
        log.report(30 if name == "asis" else 24, 2, skip=3)


class Counters(ctypes.Structure):
    _fields_ = [("cb", w.DWORD), ("faults", w.DWORD)] + [(n, ctypes.c_size_t) for n in
                ("peak", "working", "qpp", "qp", "qnpp", "qnp", "page", "peakpage", "private")]


def used(p):
    """the player's memory: .private, .working, in bytes"""
    handle = ctypes.windll.kernel32.OpenProcess(0x1000 | 0x10, False, p.process.pid)
    c = Counters(cb=ctypes.sizeof(Counters))
    ctypes.windll.psapi.GetProcessMemoryInfo(ctypes.c_void_p(handle), ctypes.byref(c), c.cb)
    ctypes.windll.kernel32.CloseHandle(ctypes.c_void_p(handle))
    return c


def memory(work):
    """five pieces of 55 s on show, minimised between them (and the GPU lock free for others)"""
    lock = "H:/Temp/gpu-test.lock"

    def take():
        for _ in range(900):
            try:
                with open(lock, "x") as f:  # closed again: an open file cannot be removed
                    f.write("f5low-player window agent\n")
                return
            except FileExistsError:
                time.sleep(1)
        raise SystemExit("GPU lock held")

    p, handle = None, None
    for piece in range(5):
        take()
        try:
            if p is None:
                p = Player(work, "memory", ["fake:fps=24,size=1280x720,dur=900"])
                handle = ctypes.windll.kernel32.OpenProcess(0x1000 | 0x10, False, p.process.pid)
            else:
                user.ShowWindow(p.window, 4)
                user.SetWindowPos(p.window, 1, 0, 0, 0, 0, 0x0013)
            samples = []
            for k in range(11):
                p.wait(5)
                c = used(p)
                handles = w.DWORD()
                ctypes.windll.kernel32.GetProcessHandleCount(ctypes.c_void_p(handle), ctypes.byref(handles))
                samples.append((c.private / 2**20, c.working / 2**20, handles.value))
                if k % 2:  # something to do besides playing: seek, another size, another DPI
                    p.key(0x27, 0.1)
                    p.size(800 + 80 * (k % 3), 460 + 40 * (k % 3), 0.1)
            print("piece %d: private MB %s; working %.0f MB, handles %d" %
                  (piece + 1, " ".join("%.0f" % s[0] for s in samples), samples[-1][1], samples[-1][2]), flush=True)
            user.ShowWindow(p.window, 7)  # SW_SHOWMINNOACTIVE
        finally:
            os.remove(lock)
        if piece < 4:
            p.wait(5)
    log = p.close()
    print(log.summary)


if __name__ == "__main__":
    work = os.path.abspath(sys.argv[1])
    os.makedirs(work, exist_ok=True)
    globals()[sys.argv[2]](work)
    sys.exit(check.failed != 0)
