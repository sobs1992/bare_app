#!/usr/bin/env python3
"""
The components of the plan's stage B-2 (docs/ARCHITECTURE.md "Сетка
экранов", invariants 8, 9, 12; B4, B7, B9), on both grids (-p pc-mem
480x320, pc-wide 854x480), in Russian and in English:

  1. one notification (invariant 8): every kind control posts (the FIFO's
     "notify") shows on the one plate ("D note: ...") at home, in the
     settings and over a game; none is cut or out of the grid (the plate
     measures itself under BARE_APP_UI_CHECK=1: "ui-check: a notification
     ..."); a volume shown changes in place, a message under it waits and
     comes back after it (never two plates);
  2. one keyboard (invariant 9): typed with the D-pad as a player does
     (the moves worked out from the keys' geometry, widgets/keyboard.c),
     all four pages, erase, done and cancel, in every place that types:
     the Wi-Fi key (done joins the network, a short key is refused, cancel
     joins nothing), a file's new name, a new folder, the editor's text
     (done saves, the file on disk is checked);
  3. the controls' drawing (B7): each control's label is the game's action
     of the button it gives ([labels] / [labels.ru]), a change of a row
     changes its label at once and X puts it back, the control of the row
     in focus is lit; one stick: the Go Advance's shape;
  4. the library's covers (B9): each made once a size, never decoded again
     while the library scrolls down and up twice (the frame log's
     "decode:"; before, LVGL's 4 MB cache held 17 of 30 and decoded them
     again on every pass).

usage: ui_widgets.py BARE_APP FAKE_GAME WORKDIR [part...]   (part: notes kb pad covers)
UI_WIDGETS_KEEP=1 keeps WORKDIR and the logs.
"""
import os
import re
import shutil
import signal
import subprocess
import sys
import time

BARE_APP, FAKE, WORK = sys.argv[1:4]
PARTS = sys.argv[4:] or ["notes", "kb", "pad", "covers"]
PLATFORMS = ["pc-mem", "pc-wide"]
LANGS = ["ru", "en"]
failures = []


def script_ms(words):
    ms = 0
    for w in words.split():
        if w.startswith("wait:"):
            ms += int(w[5:])
        elif "=" in w:
            ms += 150
        else:
            ms += (int(w.split(":")[1]) if ":" in w else 30) + 150
    return ms


def run(platform, lang, steps, games=None, home_files=None, env_extra=None, tag="run"):
    """games: {dir: ini text, or (ini text, cover PNG bytes)}; home_files:
    {name: bytes}; returns the log and HOME's files and directories"""
    work = os.path.join(WORK, tag)
    shutil.rmtree(work, ignore_errors=True)
    home = os.path.join(work, "home")
    os.makedirs(home)
    for name, data in (home_files or {}).items():
        with open(os.path.join(home, name), "wb") as f:
            f.write(data)
    gdir = os.path.join(work, "games")
    os.makedirs(gdir)
    for d, ini in (games or {}).items():
        os.makedirs(os.path.join(gdir, d))
        cover = None
        if isinstance(ini, tuple):
            ini, cover = ini
        with open(os.path.join(gdir, d, "game.ini"), "w") as f:
            f.write(ini.replace("@FAKE@", FAKE))
        if cover:
            with open(os.path.join(gdir, d, "cover.png"), "wb") as f:
                f.write(cover)
    env = dict(os.environ)
    env.update({
        "HOME": home,
        "BARE_APP_CONFIG": os.path.join(work, "bare_app.conf"),
        "BARE_APP_CTL": os.path.join(work, "ctl"),
        "BARE_APP_NATIVE_DIRS": gdir,
        "BARE_APP_NATIVE_DATA": os.path.join(work, "data"),
        "BARE_APP_WINE_GAMES": os.path.join(work, "none"),
        "BARE_APP_LANG": lang,
        "BARE_APP_UI_CHECK": "1",
    })
    env.update(env_extra or {})
    env.pop("BARE_APP_SHOT", None)
    logpath = os.path.join(work, "log")
    with open(logpath, "w") as log:
        p = subprocess.Popen([BARE_APP, "--platform", platform, "-v"], stdin=subprocess.PIPE,
                             stdout=log, stderr=log, env=env)
        for _ in range(100):
            if os.path.exists(env["BARE_APP_CTL"]):
                break
            time.sleep(0.05)
        time.sleep(0.8)
        for st in steps:
            if isinstance(st, tuple) and st[0] == "ctl":
                with open(env["BARE_APP_CTL"], "w") as f:
                    f.write(st[1] + "\n")
                time.sleep(st[2] if len(st) > 2 else 0.8)
            elif isinstance(st, tuple) and st[0] == "sleep":
                time.sleep(st[1])
            else:
                p.stdin.write((st + "\n").encode())
                p.stdin.flush()
                time.sleep(script_ms(st) / 1000 + 0.05)
        time.sleep(0.3)
        p.send_signal(signal.SIGTERM)
        try:
            p.wait(10)
        except subprocess.TimeoutExpired:
            p.kill()
    listing = {}
    for d, dirs, files in os.walk(home):
        for n in files:
            with open(os.path.join(d, n), "rb") as f:
                listing[os.path.relpath(os.path.join(d, n), home)] = f.read()
        for n in dirs:
            listing[os.path.relpath(os.path.join(d, n), home) + "/"] = None
    with open(logpath, errors="replace") as f:
        return f.read(), listing


def expect(name, cond, why=""):
    print("%-72s %s" % (name, "ok" if cond else "FAIL: " + why), flush=True)
    if not cond:
        failures.append("%s: %s" % (name, why))


def problems(log, what=""):
    return [p for p in re.findall(r"\] W ui-check: (.*)", log) if what in p]


# ---- 1. notifications -------------------------------------------------------

NOTES = [
    ("battery-low 12", None),
    ("charger 1", None), ("charger 0", None),
    ("wifi-joined 0", None), ("wifi-wrong-key 0", None), ("wifi-failed 0", None),
    ("bt-paired 0 Pro Controller (2)", "Pro Controller (2)"),
    ("bt-connected 1 HUAWEI FreeBuds 5", "HUAWEI FreeBuds 5"),
    ("bt-connected 0 HUAWEI FreeBuds 5", "HUAWEI FreeBuds 5"),
    ("bt-failed 1 Xbox Wireless Controller", "Xbox Wireless Controller"),	# no answer, connecting
    ("bt-failed 258 Xbox Wireless Controller", "Xbox Wireless Controller"),	# refused, pairing
    ("report 1 reports/bare-report-2026-11-28-0142.tar.gz", "bare-report"),
    ("report 0", None),
    ("update-failed 0", None),
]


def notes():
    games = {"g00": "name = Game 00\nexe = @FAKE@\n"}
    for pf in PLATFORMS:
        for lang in LANGS:
            # the queue first (nothing shown before it): a message, a volume
            # over it twice (in place), the message again after it
            steps = [("sleep", 2.5), ("ctl", "notify bt-connected 1 Queue Pad", 0.3),
                     ("ctl", "notify volume 30", 0.3), ("ctl", "notify volume 35", 5.0)]
            for cmd, _ in NOTES:
                steps.append(("ctl", "notify " + cmd, 2.8))
            # the volume of each output, at home
            for v in (0, 256 + 40, 512 + 100):
                steps.append(("ctl", "notify volume %d" % v, 1.8))
            # in the settings and over a game
            steps += [("ctl", "open settings", 1.0), ("ctl", "notify wifi-wrong-key 0", 2.8), ("ctl", "back", 1.0),
                      ("ctl", "launch Game 00", 2.0), ("ctl", "notify volume 45", 0.5),
                      ("ctl", "notify battery-low 5", 2.8), ("ctl", "quit-game", 1.5)]
            log, _ = run(pf, lang, steps, games=games, tag="notes-%s-%s" % (pf, lang))
            name = "notes %s %s" % (pf, lang)
            shown = re.findall(r"\] D note: (.*)", log)
            msgs = [s for s in shown if s.startswith("message: ")]
            expect(name + ": every kind shown", len([m for m in msgs if "Queue Pad" not in m]) >= len(NOTES) + 1,
                   "%d messages of %d" % (len(msgs), len(NOTES) + 1))
            for cmd, text in NOTES:
                if text:
                    expect("%s: %s" % (name, cmd.split()[0]), any(text in m for m in msgs), "not shown")
            levels = [s for s in shown if s.startswith("level ")]
            expect(name + ": the volume of each output", all("level %d sink %d" % (p, k) in levels
                                                              for p, k in ((0, 0), (40, 1), (100, 2))), str(levels))
            seq = [s for s in shown if "Queue Pad" in s or s in ("level 30 sink 0", "level 35 sink 0")]
            expect(name + ": a volume over a message, the message after it",
                   seq[:1] and "Queue Pad" in seq[0] and "level 30 sink 0" in seq and "level 35 sink 0" in seq
                   and "Queue Pad" in seq[-1] and seq.index("level 35 sink 0") < len(seq) - 1, str(seq))
            # over the game: its screen (4) shown when the plate is
            game_part = log[log.find("launch"):] if "launch" in log else ""
            expect(name + ": over a game", "level 45 sink 0" in game_part, "no volume plate over the game")
            bad = problems(log, "notification")
            expect(name + ": none cut, none out of the grid", not bad, "; ".join(sorted(set(bad))[:4]))


# ---- 2. the keyboard ----------------------------------------------------------

PAGES = {
    "lower": ["qwertyuiop\b", "asdfghjkl-_", "^zxcvbnm.,@"],
    "upper": ["QWERTYUIOP\b", "ASDFGHJKL-_", "^ZXCVBNM.,@"],
    "sym": ["1234567890\b", "-/:;()$&@\"'", "^.,?!#%*+=_"],
    "sym2": ["[]{}<>^`\\|\b", "~/:;()$&@\"'", "^.,?!#%*+=_"],
}
BOTTOM = [4, 2, 10, 2, 5]	# page, left, space, right, done (half keys)


def geometry(pf):
    """the keys' middles (x) per row, as widgets/keyboard.c lays them out"""
    h_px, w_px = (320, 480) if pf == "pc-mem" else (480, 854)
    cell = h_px // 16
    margin = cell + (w_px - w_px // cell * cell) // 2
    width = w_px - 2 * margin
    gap = max((3 * cell + 10) // 20, 2)
    half = (width - 10 * gap) / 23
    rows = []
    for halves in ([2] * 10 + [3], [2] * 11, [3] + [2] * 10, BOTTOM):
        x = int((width - (sum(halves) * half + (len(halves) - 1) * gap)) / 2)
        mids = []
        for hv in halves:
            w = int(hv * half + 0.5)
            mids.append((x + x + w - 1) // 2)
            x += w + gap
        rows.append(mids)
    return rows


class Typist:
    """the presses that type a text, from the key in focus (0, 0) and the
    page a..z, as a player walks the keys"""

    def __init__(self, pf):
        self.rows = geometry(pf)
        self.page, self.r, self.c = "lower", 0, 0
        self.out = []

    def press(self, w):
        self.out.append(w + " wait:60")

    def go(self, r, c):
        while self.r != r:
            down = (r - self.r) % 4 <= 2
            nr = (self.r + (1 if down else -1)) % 4
            mid = self.rows[self.r][self.c]
            self.c = min(range(len(self.rows[nr])), key=lambda i: (abs(self.rows[nr][i] - mid), i))
            self.r = nr
            self.press("down" if down else "up")
        n = len(self.rows[r])
        right = (c - self.c) % n <= n // 2
        while self.c != c:
            self.c = (self.c + (1 if right else -1)) % n
            self.press("right" if right else "left")

    def to_page(self, page):
        # Y: a..z -> A..Z -> 1#2 -> a..z; the second page of signs by its shift key
        if page == self.page:
            return
        if page == "sym2":
            self.to_page("sym")
            self.go(2, 0)
            self.press("a")
            self.page = "sym2"
            return
        if self.page == "sym2":
            self.go(3, 0)	# the page key: back to a..z
            self.press("a")
            self.page = "lower"
        order = ["lower", "upper", "sym"]
        while self.page != page:
            self.press("y")
            self.page = order[(order.index(self.page) + 1) % 3]

    def type(self, text):
        for ch in text:
            if ch == " ":
                self.go(3, 2)
                self.press("a")
                continue
            for page in (self.page, "lower", "upper", "sym", "sym2"):
                hit = [(r, row.index(ch)) for r, row in enumerate(PAGES[page]) if ch in row and ch != "^"]
                if hit:
                    break
            self.to_page(page)
            self.go(*hit[0])
            self.press("a")
        return self.steps()

    def steps(self):
        s, self.out = " ".join(self.out), []
        return s


def kb():
    nets_down = 3	# Wi-Fi: the switch, Home (connected), Cafe guests, Neighbour (secured, new)
    for pf in PLATFORMS:
        for lang in LANGS:
            name = "keyboard %s %s" % (pf, lang)
            # the Wi-Fi key: a short one refused, then one the sim takes, done
            t = Typist(pf)
            steps = [("ctl", "open wifi", 1.5), "down wait:150 " * nets_down + "a wait:800",
                     t.type("pass"), "f1 wait:400", t.type("1234"), "x wait:100", t.type("4"), "f1 wait:2500"]
            log, _ = run(pf, lang, steps, tag="kb-wifi-%s-%s" % (pf, lang))
            expect(name + ": a short key refused", re.search(r"kb: done: 4 chars", log) and
                   re.search(r"note: message: .*(8|63)", log), "no refusal")
            expect(name + ": the key typed, erased, done", "kb: done: 8 chars" in log, "no done with 8 chars")
            expect(name + ": Wi-Fi joined with it", "connected (Neighbour)" in log, "not joined")
            # cancel: nothing joined
            t = Typist(pf)
            log, _ = run(pf, lang, [("ctl", "open wifi", 1.5), "down wait:150 " * nets_down + "a wait:800",
                                    t.type("pass1234"), "b wait:2000"], tag="kb-wifi-b-%s-%s" % (pf, lang))
            expect(name + ": B cancels the key", "kb: cancel" in log and "connected (Neighbour)" not in log,
                   "cancel not seen or joined")
            # a file's name: all four pages, erase, done; a new folder; cancel
            t = Typist(pf)
            files = {"notes.txt": b"hello\n"}
            steps = [("ctl", "open files", 1.0), "down wait:200 x wait:400 down wait:150 a wait:600",
                     t.type("Q1[x"), "x wait:100", "f1 wait:1200",
                     "x wait:400 down wait:150 down wait:150 down wait:150 a wait:600"]
            t2 = Typist(pf)
            steps += [t2.type("new dir"), "f1 wait:1200"]
            log, home = run(pf, lang, steps, home_files=files, tag="kb-files-%s-%s" % (pf, lang))
            expect(name + ": rename typed on four pages", "notes.txtQ1[" in home, str(sorted(home)))
            expect(name + ": a new folder", "new dir/" in home, str(sorted(home)))
            t = Typist(pf)
            log, home = run(pf, lang, [("ctl", "open files", 1.0), "down wait:200 x wait:400 down wait:150 a wait:600",
                                       t.type("zz"), "b wait:600"], home_files=files, tag="kb-files-b-%s-%s" % (pf, lang))
            expect(name + ": B leaves the name", "notes.txt" in home and "kb: cancel" in log, str(sorted(home)))
            # the editor: Y shows the keys under the text, A types, F1 saves, B hides
            t = Typist(pf)
            log, home = run(pf, lang, [("ctl", "open files", 1.0), "down wait:200 a wait:900 y wait:500",
                                       t.type("ok "), "f1 wait:1200 b wait:400 b wait:600"],
                            home_files=files, tag="kb-ed-%s-%s" % (pf, lang))
            expect(name + ": the editor saved what was typed", home.get("notes.txt") == b"ok hello\n",
                   repr(home.get("notes.txt")))
            expect(name + ": no list or hint problems", not problems(log), "; ".join(problems(log)[:3]))


# ---- 3. the controls' drawing ---------------------------------------------------

PAD_GAME = ("name = Pad Game\nexe = @FAKE@\n[labels]\na = jump\nb = run\nx = fire\nstick = walk\n"
            "[labels.ru]\na = прыжок\nb = бег\nx = огонь\nstick = ходьба\n")


def pad():
    for pf in PLATFORMS:
        for lang in LANGS:
            name = "controls drawing %s %s" % (pf, lang)
            a, b = ("прыжок", "бег") if lang == "ru" else ("jump", "run")
            steps = [("sleep", 2.5), "y wait:900 a wait:900", "down wait:150 " * 4, "right wait:400",
                     "x wait:400", "down wait:150 " * 20]
            log, _ = run(pf, lang, steps, games={"pad": PAD_GAME}, tag="pad-%s-%s" % (pf, lang))
            labels = re.findall(r"\] D padmap: (.*)", log)
            expect(name + ": labels of the game's", "a = " + a in labels and "b = " + b in labels and
                   "lstick = " + ("ходьба" if lang == "ru" else "walk") in labels, str(labels[:12]))
            i = labels.index("focus a") if "focus a" in labels else -1
            after = labels[i:] if i >= 0 else []
            expect(name + ": the row in focus lit", i >= 0 and "focus up" in labels, str(labels[:8]))
            expect(name + ": a change shows at once, X puts it back",
                   "a = " + b in after and after.index("a = " + b) < len(after) - 1 and
                   "a = " + a in after[after.index("a = " + b):], str(after[:10]))
            expect(name + ": a stick's rows light the stick", "focus lstick" in labels, "no stick focus")
            expect(name + ": two sticks drawn", any(l.startswith("two sticks") for l in labels), str(labels[:2]))
            expect(name + ": labels beside it on the big screen only",
                   any(("labels" if pf == "pc-wide" else "no labels") == l.split(", ")[-1] for l in labels
                       if "sticks" in l or "stick," in l), str(labels[:2]))
            # one stick: the Go Advance's shape
            log, _ = run(pf, lang, ["lx=0 ly=0", ("sleep", 2.5), "y wait:900 a wait:900"],
                         games={"pad": PAD_GAME}, tag="pad1-%s-%s" % (pf, lang))
            expect(name + ": one stick: its shape", "padmap: one stick" in log, "not the one-stick shape")


# ---- 4. the library's covers ------------------------------------------------------

def covers():
    from PIL import Image
    import io
    games = {}
    for i in range(30):
        im = Image.new("RGB", (240, 240), (30 + 7 * i, 90, 200 - 5 * i))
        buf = io.BytesIO()
        im.save(buf, "PNG")
        games["g%02d" % i] = ("name = Game %02d\nexe = @FAKE@\n" % i, buf.getvalue())
    for pf in PLATFORMS:
        name = "covers %s" % pf
        steps = [("sleep", 3.0), "right wait:100 " * 11, "a wait:2500"]
        for _ in range(2):
            steps += ["down wait:250 " * 7, "up wait:250 " * 7]
        log, _ = run(pf, "en", steps, games=games, env_extra={"BARE_APP_FRAME_LOG": "1"}, tag="covers-" + pf)
        dec = re.findall(r"\] I decode: \d+ us A:(\S+)", log)
        # from the first press of Down on: the library scrolls
        at = log.find("D view: down down")
        later = re.findall(r"\] I decode: \d+ us A:(\S+)", log[at:]) if at >= 0 else ["(never scrolled)"]
        per = {}
        for d in dec:
            per[d] = per.get(d, 0) + 1
        expect(name + ": no cover decoded while the library scrolls", not later, "%d decodes then" % len(later))
        expect(name + ": all 30 made", len(per) == 30, "%d covers" % len(per))
        expect(name + ": none not decoded", "W covers: " not in log, "a cover failed")
        expect(name + ": no list problem", not problems(log), "; ".join(problems(log)[:3]))


for part in PARTS:
    globals()[part]()
if not os.environ.get("UI_WIDGETS_KEEP"):
    shutil.rmtree(WORK, ignore_errors=True)
if failures:
    print("\n".join("FAIL " + f for f in failures))
    sys.exit(1)
print("ok")
