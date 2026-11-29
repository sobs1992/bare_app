#!/usr/bin/env python3
"""
The components of the plan's stage B-2 (docs/ARCHITECTURE.md "Сетка
экранов", invariants 8, 9, 12; B4, B7, B9), on both grids (-p pc-mem
480x320, pc-wide 854x480), in Russian and in English:

  1. one notification (invariant 8): every kind control posts (the FIFO's
     "notify") shows on the one plate ("note: ...") at home, in the
     settings and over a game; none is cut or out of the grid (the plate
     measures itself under BARE_APP_UI_CHECK=1: "ui-check: a notification
     ..."); a volume shown changes in place, a message under it waits and
     comes back after it (never two plates);
  2. one keyboard (invariant 9): typed with the D-pad as a player does
     (the moves worked out from the keys' geometry, widgets/keyboard.c),
     all three pages and the digits' row, erase, done and cancel, in every place that types:
     the Wi-Fi key (done joins the network, a short key is refused, cancel
     joins nothing), a file's new name, a new folder, the editor's text
     (done saves, the file on disk is checked);
  3. the controls (round 3): the device drawn without labels, as large as
     its column; the control of the row in focus lit (on a shot: the
     accent in it, in no other control); under the drawing the caption:
     the button's name and the game's action whole ([labels] /
     [labels.ru], a [labels]-only recipe in Russian too), what the console
     keeps in grey; the list's rows the button and its action, the value
     only in focus or changed; a change shows at once and X puts it back;
     one stick: the Go Advance's shape; every recipe's every button with
     an action labelled in both languages (part recipes);
  4. the library's covers (B9): each made once a size, never decoded again
     while the library scrolls down and up twice (the frame log's
     "decode:"; before, LVGL's 4 MB cache held 17 of 30 and decoded them
     again on every pass).

usage: ui_widgets.py BARE_APP FAKE_GAME WORKDIR [part...]   (part: notes messages kb pad recipes covers)
UI_WIDGETS_KEEP=1 keeps WORKDIR and the logs.
"""
import os
import re
import shutil
import signal
import subprocess
import sys
import time

import uicheck

BARE_APP, FAKE, WORK = sys.argv[1:4]
PARTS = sys.argv[4:] or ["notes", "messages", "kb", "pad", "covers"]	# recipes: ctest ui_recipes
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


def run(platform, lang, steps, games=None, home_files=None, env_extra=None, tag="run", allow=(), wine=None,
        wine_ini=None, native_ini=None, shot=False):
    """games: {dir: ini text, or (ini text, cover PNG bytes)}; home_files:
    {name: bytes}; shot: the screen at the exit in WORK/tag/shot.ppm;
    returns the log and HOME's files and directories"""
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
    for d, ini in (native_ini or {}).items():	# a recipe's game.ini as it is
        os.makedirs(os.path.join(gdir, d), exist_ok=True)
        with open(os.path.join(gdir, d, "game.ini"), "w") as f:
            f.write(ini)
    wdir = os.path.join(work, "wine")
    for d, ini in (wine_ini or {}).items():	# a recipe's wine.ini as it is
        os.makedirs(os.path.join(wdir, d), exist_ok=True)
        with open(os.path.join(wdir, d, "wine.ini"), "w") as f:
            f.write(ini)
    for d, (ini, cover, cover_at) in (wine or {}).items():
        os.makedirs(os.path.join(wdir, d, os.path.dirname(cover_at)), exist_ok=True)
        with open(os.path.join(wdir, d, "wine.ini"), "w") as f:
            f.write(ini)
        with open(os.path.join(wdir, d, cover_at), "wb") as f:
            f.write(cover)
    env = dict(os.environ)
    env.update({
        "HOME": home,
        "BARE_APP_CONFIG": os.path.join(work, "bare_app.conf"),
        "BARE_APP_CTL": os.path.join(work, "ctl"),
        "BARE_APP_NATIVE_DIRS": gdir,
        "BARE_APP_NATIVE_DATA": os.path.join(work, "data"),
        "BARE_APP_WINE_GAMES": wdir if wine or wine_ini else os.path.join(work, "none"),
        "BARE_APP_LANG": lang,
    })
    env.update(uicheck.ENV)
    env.update(env_extra or {})
    env.pop("BARE_APP_SHOT", None)
    if shot:
        env["BARE_APP_SHOT"] = os.path.join(work, "shot.ppm")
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
            elif isinstance(st, tuple) and st[0] == "call":
                st[1]()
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
        log = f.read()
    uicheck.verify("%s %s %s" % (tag, platform, lang), log, failures, allow)
    # the controls' drawing as large as its column lets (round 3: no
    # labels beside it): the column's whole width or all of its height over
    # the caption (the controls log the column, the drawing logs the device)
    small, col = [], None
    for m in re.finditer(r"\] D controls: the column (\d+) x (\d+) over the caption|\] D padmap: the device "
                         r"(-?\d+)\.\.(-?\d+) x (-?\d+)\.\.(-?\d+) in ", log):
        if m.group(1):
            col = (int(m.group(1)), int(m.group(2)))
        elif col:
            x1, x2, y1, y2 = (int(m.group(k)) for k in range(3, 7))
            if abs((x2 - x1) - col[0]) > 2 and abs((y2 - y1) - col[1]) > 2:
                small.append(((x2 - x1, y2 - y1), col))
            col = None
    if small:
        failures.append("%s %s %s: the device smaller than its column: %s" % (tag, platform, lang, small[:2]))
        print("%-72s FAIL: the device smaller than its column: %s" % (tag, small[:2]), flush=True)
    return log, listing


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
    # a path longer than the notification's old 47 bytes: its end there too
    # (shortened in its middle if it must be: B-2's review 13)
    ("report 2 /data/reports/bare-report-Sid-Meiers-Pirates-2026-11-28-0412.tar.gz", "0412.tar.gz"),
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
            shown = re.findall(r"\] [DI] note: (.*)", log)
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


# ---- 1b. every message's words (B-2's review 3) ------------------------------
#
# The messages are found in the code: every call of ui_note() / ui_note_ex()
# of src/ (but the plate's own file), the S_ strings in its arguments, a name
# of somebody else's where ui_note_ex() has one. A call whose words are made
# of something else (formatted before it) must be in COMPOSED, or the test
# fails: no message goes untested. Each is shown (the FIFO's "note", as the
# screen would) in Russian and English on both grids with a long name: none
# may be cut ("ui-check: a notification cut"), the name alone shortened.

SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src")
LONG_NAME = "A rather long name of somebody else's 2026-11-28-0412.tar.gz"
# the calls whose words are composed before them: file, a part of the call,
# the messages it makes (S_ ids joined by "\n" or a format; "%s" the name's place)
COMPOSED = {
    ("backend.c", "BATTERY_EMPTY, UI_NOTE_WARN, text"): [["S_BATTERY_LOW_FMT"]],
    ("backend.c", "text, NULL, 6000"): [["S_UPD_LAST_FAILED", "\n", "S_UPD_LAST_FAILED_WHY"]],
    ("game.c", "text, NULL, BATTERY_WARN_MS"): [["S_BATTERY_LOW_FMT", "\n", "S_BATTERY_PLUG_IN"]],
    ("files.c", "fmt, name"): [["%s: ", e] for e in ("S_FILES_ERR_ROFS", "S_FILES_ERR_NOSPC", "S_FILES_ERR_EXIST",
                                                      "S_FILES_ERR_ACCES", "S_FILES_ERR_NOTEMPTY",
                                                      "S_FILES_ERR_INVAL", "S_FILES_ERR_NOENT", "S_FILES_ERR_BIG",
                                                      "S_FILES_ERR_BINARY", "S_FILES_ERR_BUSY")],
    ("web.c", "why, c->web.why"): [["S_WEB_PIN_FAILED", ": %s"]],
    ("backend.c", "tone, text, name, 200"): [],	# the FIFO's own (this test)
}


def c_strings(part):
    import codecs
    out = ""
    for m in re.finditer(r'"((?:[^"\\]|\\.)*)"', part):
        out += codecs.escape_decode(m.group(1).encode())[0].decode("utf-8")
    return out


def strings():
    with open(os.path.join(SRC, "gui", "view", "core", "i18n.c"), encoding="utf-8") as f:
        text = f.read()
    out = {}
    for m in re.finditer(r'\[(S_[A-Z0-9_]+)\]\s*=\s*\{(.*?)\}\s*,\s*\n', text, re.S):
        body = m.group(2)
        r = body.find("RU(")
        en = c_strings(body[:r] if r >= 0 else body)
        out[m.group(1)] = (en, c_strings(body[r:]) if r >= 0 else en)
    return out


def calls():
    """(file, the call's arguments, its tone) of every message shown"""
    found = []
    for d, _, files in os.walk(SRC):
        for n in files:
            if not n.endswith(".c") or n == "notify.c":
                continue
            with open(os.path.join(d, n), encoding="utf-8") as f:
                text = f.read()
            for m in re.finditer(r"\bui_note(_ex)?\(", text):
                i, depth = m.end(), 1
                while depth:
                    depth += {"(": 1, ")": -1}.get(text[i], 0)
                    i += 1
                found.append((n, m.group(1) == "_ex", text[m.end():i - 1]))
    return found


def top_args(args):
    out, depth, cur = [], 0, ""
    for ch in args:
        if ch in "([":
            depth += 1
        elif ch in ")]":
            depth -= 1
        if ch == "," and not depth:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    return out + [cur.strip()]


def message_texts():
    """every message: (what it is, tone, en text, ru text, a name or None)"""
    tr = strings()
    msgs, unknown = [], []

    def fill(t):
        return t.replace("%d", "100").replace("%%", "%")

    for fname, ex, args in calls():
        a = top_args(args)
        tone = "warn" if "UI_NOTE_WARN" in args else "ok" if "UI_NOTE_OK" in args else "info"
        named = ex and len(a) > 3 and a[3] != "NULL"
        key = next((k for k in COMPOSED if k[0] == fname and k[1] in args), None)
        if key:
            for parts in COMPOSED[key]:
                en = ru = ""
                for x in parts:
                    en += fill(tr[x][0]) if x in tr else x
                    ru += fill(tr[x][1]) if x in tr else x
                msgs.append(("+".join(p for p in parts if p.startswith("S_")), tone, en, ru,
                             LONG_NAME if "%s" in en else None))
            continue
        ids = [i for i in re.findall(r"\bS_[A-Z0-9_]+", args) if i in tr]
        if not ids:
            unknown.append("%s: ui_note%s(%s)" % (fname, "_ex" if ex else "", args[:60]))
            continue
        for i in ids:
            en, ru = fill(tr[i][0]), fill(tr[i][1])
            msgs.append((i, tone, en, ru, LONG_NAME if named else None))
    return msgs, unknown


def messages():
    msgs, unknown = message_texts()
    expect("messages: every call's words known", not unknown, "; ".join(unknown[:4]))
    expect("messages: found in the code", len(msgs) >= 40, "%d" % len(msgs))
    for pf in PLATFORMS:
        for lang in LANGS:
            steps = [("sleep", 2.0)]
            for what, tone, en, ru, name in msgs:
                text = (ru if lang == "ru" else en).replace("\n", "\\n")
                steps.append(("ctl", "note %s %s%s" % (tone, text, "\t" + name if name else ""), 0.35))
            log, _ = run(pf, lang, steps, tag="msgs-%s-%s" % (pf, lang))
            shown = re.findall(r"\] [DI] note: message: (.*)", log)
            expect("messages %s %s: each shown" % (pf, lang), len(shown) == len(msgs),
                   "%d of %d" % (len(shown), len(msgs)))
            cut = [p for p in re.findall(r"\] W ui-check: (.*)", log) if "notification" in p]
            expect("messages %s %s: none cut" % (pf, lang), not cut, "; ".join(cut[:3]))
            # the application's words whole: only a name ever shortened
            for (what, tone, en, ru, name), line in zip(msgs, shown):
                words = (ru if lang == "ru" else en).replace("%s", " ").replace("\n", " ").split()
                missing = [w for w in words if w not in line]
                if missing:
                    expect("messages %s %s: %s whole" % (pf, lang, what), False, "%s not in %r" % (missing, line))
                    break


# ---- 2. the keyboard ----------------------------------------------------------

# the top row the digits on every page (round 2's R4), then the page's rows
DIGITS = "1234567890\b"
PAGES = {
    "lower": [DIGITS, "qwertyuiop-", "asdfghjkl_@", "^zxcvbnm.,"],
    "upper": [DIGITS, "QWERTYUIOP-", "ASDFGHJKL_@", "^ZXCVBNM.,"],
    "sym": [DIGITS, "-/:;()$&@\"'", ".,?!#%*+=_~", "\\[]{}<>^`|"],
}
KB_ROWS = 5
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
    for halves in ([2] * 10 + [3], [2] * 11, [2] * 11, [3] + [2] * 9, BOTTOM):
        x = int((width - (sum(halves) * half + (len(halves) - 1) * gap)) / 2)
        mids = []
        for hv in halves:
            w = int(hv * half + 0.5)
            mids.append((x + x + w - 1) // 2)
            x += w + gap
        rows.append(mids)
    return rows


class Typist:
    """the presses that type a text, from the key in focus (1, 0: "q") and the
    page a..z, as a player walks the keys"""

    def __init__(self, pf):
        self.rows = geometry(pf)
        self.page, self.r, self.c = "lower", 1, 0	# on "q" (the digits are row 0)
        self.out = []

    def press(self, w):
        self.out.append(w + " wait:60")

    def go(self, r, c):
        while self.r != r:
            down = (r - self.r) % KB_ROWS <= KB_ROWS // 2
            nr = (self.r + (1 if down else -1)) % KB_ROWS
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
        # Y: a..z -> A..Z -> signs -> a..z
        if page == self.page:
            return
        order = ["lower", "upper", "sym"]
        while self.page != page:
            self.press("y")
            self.page = order[(order.index(self.page) + 1) % 3]

    def type(self, text):
        for ch in text:
            if ch == " ":
                self.go(4, 2)
                self.press("a")
                continue
            for page in (self.page, "lower", "upper", "sym"):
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
                   re.search(r"kb: refused: .*(8|63)", log), "no refusal under the field")
            expect(name + ": the key typed, erased, done", "kb: done: 8 chars" in log, "no done with 8 chars")
            expect(name + ": Wi-Fi joined with it", "connected (Neighbour)" in log, "not joined")
            # digits among letters with no change of page (round 2's R4)
            t = Typist(pf)
            steps = [("ctl", "open wifi", 1.5), "down wait:150 " * nets_down + "a wait:800",
                     t.type("a1b2c3d4"), "f1 wait:2500"]
            log, _ = run(pf, lang, steps, tag="kb-digits-%s-%s" % (pf, lang))
            expect(name + ": digits typed on a..z, the page never changed",
                   "kb: done: 8 chars, page 0" in log and "kb: page:" not in log and " y wait" not in " ".join(
                       s for s in steps if isinstance(s, str)), str(re.findall(r"kb: (?:done|page).*", log)))
            # cancel: nothing joined
            t = Typist(pf)
            log, _ = run(pf, lang, [("ctl", "open wifi", 1.5), "down wait:150 " * nets_down + "a wait:800",
                                    t.type("pass1234"), "b wait:2000"], tag="kb-wifi-b-%s-%s" % (pf, lang))
            expect(name + ": B cancels the key", "kb: cancel" in log and "connected (Neighbour)" not in log,
                   "cancel not seen or joined")
            # a file's name: all three pages and the digits, erase, done; a new folder; cancel
            t = Typist(pf)
            files = {"notes.txt": b"hello\n"}
            steps = [("ctl", "open files", 1.0), "down wait:200 x wait:400 down wait:150 a wait:600",
                     t.type("Q1[7x"), "x wait:100", "f1 wait:1200",
                     "x wait:400 down wait:150 down wait:150 down wait:150 a wait:600"]
            t2 = Typist(pf)
            steps += [t2.type("new dir"), "f1 wait:1200"]
            log, home = run(pf, lang, steps, home_files=files, tag="kb-files-%s-%s" % (pf, lang))
            expect(name + ": rename typed on three pages and the digits", "notes.txtQ1[7" in home,
                   str(sorted(home)))
            expect(name + ": a new folder", "new dir/" in home, str(sorted(home)))
            t = Typist(pf)
            log, home = run(pf, lang, [("ctl", "open files", 1.0), "down wait:200 x wait:400 down wait:150 a wait:600",
                                       t.type("zz"), "b wait:600"], home_files=files, tag="kb-files-b-%s-%s" % (pf, lang))
            expect(name + ": B leaves the name", "notes.txt" in home and "kb: cancel" in log, str(sorted(home)))
            # the editor: Y shows the keys under the text, A types, F1 saves, B hides
            # a long text scrolled down and up, with the keys and without:
            # its window whole lines (the check: "a text's window ...")
            long = "".join("Line %d: some text here\n" % i for i in range(60)).encode()
            run(pf, lang, [("ctl", "open files", 1.0), "down wait:200 a wait:900", "down wait:40 " * 30,
                           "y wait:500", "down wait:40 " * 10, "up wait:40 " * 30, "b wait:300 b wait:500"],
                home_files={"long.txt": long}, tag="kb-long-%s-%s" % (pf, lang))
            t = Typist(pf)
            log, home = run(pf, lang, [("ctl", "open files", 1.0), "down wait:200 a wait:900 y wait:500",
                                       t.type("ok "), "f1 wait:1200 b wait:400 b wait:600"],
                            home_files=files, tag="kb-ed-%s-%s" % (pf, lang))
            expect(name + ": the editor saved what was typed", home.get("notes.txt") == b"ok hello\n",
                   repr(home.get("notes.txt")))
            expect(name + ": no list or hint problems", not problems(log), "; ".join(problems(log)[:3]))


# ---- 3. the controls ------------------------------------------------------------

PAD_GAME = ("name = Pad Game\nexe = @FAKE@\n[labels]\na = jump\nb = run\nx = fire\nstick = walk\n"
            "[labels.ru]\na = прыжок\nb = бег\nx = огонь\nstick = ходьба\n")
# one action for the whole D-pad (the four directions' the same): shown as
# the D-pad's, the whole D-pad lit
PAD_DPAD = ("name = Dpad Game\nexe = @FAKE@\n[labels]\n" + "".join("%s = scroll the map\n" % d for d in
            ("up", "down", "left", "right")) + "a = click\n[labels.ru]\n" + "".join(
            "%s = прокрутка карты\n" % d for d in ("up", "down", "left", "right")) + "a = клик\n")


# every button labelled, long labels: each whole in the caption under the
# drawing (broken between words, the check: "the controls' caption ..."); a
# game with [labels] only shows them in Russian too (B-2's review 16)
PAD_FULL = ("name = Full Pad\nexe = @FAKE@\n[labels.ru]\n" +
            "".join("%s = %s\n" % (b, t) for b, t in (
                ("up", "вперёд"), ("down", "назад"), ("left", "шаг влево"), ("right", "шаг вправо"),
                ("a", "открыть дверь"), ("b", "бег"), ("x", "огонь основным оружием"), ("y", "карта местности"),
                ("l1", "стрейф и прицел"), ("r1", "огонь"), ("l2", "граната"), ("r2", "сменить оружие"),
                ("select", "журнал заданий"), ("start", "главное меню игры"), ("f1", "меню"),
                ("f2", "быстрая загрузка (в море)"), ("f3", "быстрое сохранение (в море)"), ("f4", "карта"),
                ("stick", "ходьба и бег"), ("rstick", "поворот камеры, обзор и прицеливание"),
                ("menu", "журнал заданий и карта местности"))))
# an action the caption cannot hold whole: the check says so when the
# screen opens (and again when its row has the focus)
PAD_TOO_LONG = ("name = Long Pad\nexe = @FAKE@\n[labels.ru]\na = суперкалифраджилистикэкспиалидоцио\n"
                "b = " + " ".join(["очень длинное действие"] * 12) + "\n")
PAD_EN_ONLY = "name = English Pad\nexe = @FAKE@\n[labels]\na = jump high\nb = run fast\nstick = walk around\n"
# a label of Doom's kind: LVGL would break it after the bracket (", назад"
# starting a line); the caption breaks it at a space (B-2's recheck)
PAD_BRACKET = ("name = Bracket Pad\nexe = @FAKE@\n[labels.ru]\na = открыть, выбор\n"
               "b = бег (крестовиной), назад, ещё слова\nx = огонь\n"
               "stick = ходьба, шаг в сторону\n")
# the PC's rows: every button but the power and volume keys, in this order
PC_ROWS = ["up", "down", "left", "right", "a", "b", "x", "y", "l1", "r1", "l2", "r2", "select", "start", "menu",
           "f1", "f2", "f3", "f4", "f5", "f6"]


def kept_quick_action(lang):
    """a kept row's action (the caption's): the console's"""
    return "быстрое меню" if lang == "ru" else "quick menu"


def devices_drawn():
    """each description as the drawing read it (the controls it logs) is the
    one tests/devices.py reads; the letters on the controls in their
    middle (within a pixel), all of a shape or none"""
    import devices
    for look in ("ogu", "oga", "pad"):
        d, bad = devices.parse(os.path.join(devices.DEVICES, look + ".ini"))
        want = {}
        for cid, shape, x, y, w, h, text, _ in d["controls"]:
            if cid == "dpad":
                a, l = h, (w - h) / 2
                for arm, ax, ay, aw, ah in (("up", x, y - a / 2 - l / 2, a, l), ("down", x, y + a / 2 + l / 2, a, l),
                                            ("left", x - a / 2 - l / 2, y, l, a),
                                            ("right", x + a / 2 + l / 2, y, l, a)):
                    want[arm] = ("arm", ax, ay, aw, ah)
            elif cid != "-":
                want["lstick" if cid == "stick" else cid] = (shape, x, y, w, h)
        for pf in PLATFORMS:
            for lang in LANGS:
                name = "device %s %s %s" % (look, pf, lang)
                log, _ = run(pf, lang, [("sleep", 2.5), ("ctl", "options Full Pad", 1.2), "a wait:1000",
                                        "down wait:120 " * 8], games={"full": PAD_FULL}, tag="dev-%s-%s-%s" %
                             (look, pf, lang), env_extra={"BARE_APP_DEVICE": look})
                got = {}
                for cid, shape, x, y, w, h in re.findall(
                        r"\] D padmap: control (\S+) (\w+) (-?[\d.]+) (-?[\d.]+) ([\d.]+) ([\d.]+) as", log):
                    got[cid] = (shape, float(x), float(y), float(w), float(h))
                same = set(got) == set(want) and all(
                    got[k][0] == want[k][0] and max(abs(got[k][i] - want[k][i]) for i in range(1, 5)) < 0.06
                    for k in got)
                expect(name + ": drawn as its description says", same and not bad,
                       "%s / %s" % (sorted(set(got) ^ set(want)), bad[:2]))
                texts = re.findall(r"\] D padmap: text (\S+) on (\S+): its middle ([\d.]+),([\d.]+), "
                                   r"the control's ([\d.]+),([\d.]+)", log)
                off = [(t, c) for t, c, a, b, x, y in texts if abs(float(a) - float(x)) > 1 or abs(float(b) - float(y)) > 1]
                expect(name + ": each letter in its control's middle", not off, str(off))
                lettered = {c for _, c, *_ in texts}
                shapes = {}
                for cid, shape, *_ in d["controls"]:
                    for k in (["up", "down", "left", "right"] if cid == "dpad" else [cid]):
                        shapes[k] = shape
                with_text = {c[0] for c in d["controls"] if c[6]}
                for shape in {shapes[c] for c in with_text}:
                    group = {c for c in with_text if shapes[c] == shape}
                    expect(name + ": the letters of its %ss all or none" % shape,
                           not (group & lettered) or group <= lettered, str(sorted(group - lettered)))
                # no labels and no leaders any more (round 3)
                expect(name + ": no labels, no leaders", not re.search(r"padmap: (label|leader) ", log),
                       "a label or a leader logged")


def accent_in(ppm, box, round_=False):
    """pixels of the accent colour (0x31c6ff, its anti-aliased edges) in box
    of the screen's PPM (round_: only in the circle the box holds)"""
    with open(ppm, "rb") as f:
        data = f.read()
    head = data.split(b"\n", 3)
    w, h = (int(v) for v in head[1].split())
    pix = head[3]
    x1, y1, x2, y2 = box
    cx, cy, r = (x1 + x2) / 2, (y1 + y2) / 2, (x2 - x1 + 1) / 2
    n = 0
    for y in range(max(y1, 0), min(y2 + 1, h)):
        for x in range(max(x1, 0), min(x2 + 1, w)):
            if round_ and (x - cx) ** 2 + (y - cy) ** 2 > r * r:
                continue
            r_, g, b = pix[(y * w + x) * 3:(y * w + x) * 3 + 3]
            n += b > 170 and g > 120 and r_ < 110
    return n


def drawn_at(log):
    """{control: (x1, y1, x2, y2)} as last laid out"""
    return {c: tuple(int(v) for v in xy) for c, *xy in re.findall(
        r"\] D padmap: drawn (\S+) at (-?\d+),(-?\d+)\.\.(-?\d+),(-?\d+)", log)}


def pad_lit():
    """the control of the row in focus lit on the screen (the shot at the
    exit): the accent in it, in no other control"""
    import devices
    rounds = {}
    for look in ("ogu", "oga"):
        d, _ = devices.parse(os.path.join(devices.DEVICES, look + ".ini"))
        rounds.update({("lstick" if c[0] == "stick" else c[0]): c[1] in ("circle", "stick") for c in d["controls"]})
    for pf in PLATFORMS:
        for rows, lit in ((4, "a"), (1, "down"), (22, "lstick")):
            tag = "lit-%s-%s" % (pf, lit)
            log, _ = run(pf, "ru", [("sleep", 2.5), "y wait:900 a wait:1200", "down wait:150 " * rows + "wait:500"],
                         games={"pad": PAD_GAME}, tag=tag, shot=True)
            at = drawn_at(log)
            focus = re.findall(r"\] D padmap: focus (\w+)", log)
            ppm = os.path.join(WORK, tag, "shot.ppm")
            ok = focus[-1:] == [lit] and lit in at and os.path.exists(ppm)
            counts = {c: accent_in(ppm, box, rounds.get(c, False)) for c, box in at.items()} if ok else {}
            others = {c: n for c, n in counts.items() if c != lit and n}
            expect("controls %s: %s lit, no other control" % (pf, lit),
                   ok and counts[lit] >= 5 and not others, "%s %s %s" % (focus[-1:], counts.get(lit), others))
        # one action for the whole D-pad: its four arms lit, the caption the D-pad's
        tag = "lit-%s-dpad" % pf
        log, _ = run(pf, "ru", [("sleep", 2.5), ("ctl", "options Dpad Game", 1.2), "a wait:1200", "down wait:300",
                                "up wait:500"], games={"dp": PAD_DPAD}, tag=tag, shot=True)
        at = drawn_at(log)
        ppm = os.path.join(WORK, tag, "shot.ppm")
        arms = ("up", "down", "left", "right")
        counts = {c: accent_in(ppm, box, rounds.get(c, False)) for c, box in at.items()} if os.path.exists(ppm) else {}
        focus = re.findall(r"\] D padmap: focus (\w+)", log)
        caps = re.findall(r"\] D controls: caption (.*?): (.*) \(\d+ lines", log)
        expect("controls %s: one action of the D-pad: the D-pad lit, its caption" % pf,
               focus[-1:] == ["dpad"] and counts and all(counts.get(a, 0) >= 5 for a in arms) and
               not any(n for c, n in counts.items() if c not in arms) and caps[-1:] == [("Крестовина", "прокрутка карты")],
               "%s %s %s" % (focus[-1:], counts, caps[-1:]))


# every button a row can give the game (the PC's rows: all of them), and none
PC_TARGETS = len(PC_ROWS) + 1


def pad_values():
    """the review of round 3: in the list no name and no value is ever cut,
    whatever the row shows (every button it can give the game, with the
    arrows in focus and the dot of a change; on and off; every speed; what
    the console keeps), on both grids, in both languages: Right through all
    of a button row's values (back to its own), then down; a stick's axes
    on and off, its speed up to 200 % and down to 50 %, then X. The check
    (uicheck: "a text cut", the list's labels cut, not dotted) after each key"""
    from concurrent.futures import ThreadPoolExecutor

    def one(case):
        pf, lang = case
        steps = [("sleep", 2.5), "y wait:900 a wait:1200"]
        for _ in PC_ROWS:
            steps += ["right wait:20 " * PC_TARGETS, "down wait:60"]
        for _ in range(2):	# a stick: X, Y inverted on and off, its speed
            steps += ["right wait:20 down wait:40", "right wait:20 right wait:20 down wait:40",
                      "right wait:20 " * 20 + "left wait:20 " * 30 + "x wait:60 down wait:60"]
        tag = "values-%s-%s" % (pf, lang)
        log, _ = run(pf, lang, steps, games={"pad": PAD_GAME}, tag=tag)
        vals = re.findall(r"\] D controls: value (\w+): (.*)", log)
        seen = {b for b, v in vals if "changed" in v and "in focus" in v}
        expect("controls %s %s: every button row through its values" % (pf, lang),
               len(seen) == len(PC_ROWS) - 2, "%d rows changed: %s" % (len(seen), sorted(seen)))
        expect("controls %s %s: the speeds walked" % (pf, lang),
               re.search(r"\] D value: \S+ 200%", log) and re.search(r"\] D value: \S+ 50%", log), "no 200 % / 50 %")
        width = re.findall(r"the list (\d+) px", log)
        print("controls %s %s: the list %s px" % (pf, lang, width[:1]), flush=True)

    with ThreadPoolExecutor(max_workers=4) as pool:
        list(pool.map(one, [(pf, lang) for pf in PLATFORMS for lang in LANGS]))


def pad_more():
    """a wine.ini's control without a label (The Bard's Tale's D-pad: the
    pad's own, "gamepad" its keys' word in every way): no action, grey, the
    one D-pad arm lit, not the whole D-pad; an external pad as the GO Ultra
    has it (Start F1, Select F2, Home F6): F1's row lights Start, F3's none
    and its caption says the pad has none"""
    for pf in PLATFORMS:
        log, _ = run(pf, "ru", [("sleep", 2.5), ("ctl", "options Bare Pad", 1.2), "a wait:1200", "down wait:300",
                                "up wait:500"], wine_ini={"bp": "name = Bare Pad\nexe = bp.exe\n[keys]\ndpad = pad\n"},
                     tag="bare-%s" % pf)
        caps = re.findall(r"\] D controls: caption (.*?): (.*) \(\d+ lines", log)
        focus = re.findall(r"\] D padmap: focus (\w+)", log)
        expect("controls %s: a control without a label: not an action, one arm lit" % pf,
               caps[-1:] and caps[-1][0].endswith("  Крестовина вверх") and
               caps[-1][1] == "действие не подписано (grey)" and focus[-1:] == ["up"],
               "%s %s" % (caps[-1:], focus[-1:]))
        tag = "padf-%s" % pf
        log, _ = run(pf, "ru", [("sleep", 2.5), "y wait:900 a wait:1200", "down wait:120 " * 15 + "wait:500"],
                     games={"pad": PAD_GAME}, tag=tag, shot=True,
                     env_extra={"BARE_APP_DEVICE": "pad", "BARE_APP_PAD_AS": "start=f1,select=f2,menu=f6"})
        at = drawn_at(log)
        ppm = os.path.join(WORK, tag, "shot.ppm")
        counts = {c: accent_in(ppm, box) for c, box in at.items()} if os.path.exists(ppm) else {}
        focus = re.findall(r"\] D padmap: focus (\w+)", log)
        expect("controls %s: an external pad: F1's row lights its Start" % pf,
               focus[-1:] == ["f1"] and counts.get("f1", 0) >= 5 and "control start pill" in log and
               re.search(r"control start \w+ .* as f1", log) and not any(n for c, n in counts.items() if c != "f1"),
               "%s %s" % (focus[-1:], counts))
        log, _ = run(pf, "ru", [("sleep", 2.5), "y wait:900 a wait:1200", "down wait:120 " * 17 + "wait:400"],
                     games={"pad": PAD_GAME}, tag="padf3-%s" % pf,
                     env_extra={"BARE_APP_DEVICE": "pad", "BARE_APP_PAD_AS": "start=f1,select=f2,menu=f6"})
        caps = re.findall(r"\] D controls: caption (.*?): (.*) \(\d+ lines", log)
        expect("controls %s: an external pad: F3 none of its buttons, said" % pf,
               caps[-1:] == [("F3", "на этом геймпаде нет (grey)")], str(caps[-1:]))


def pad():
    pad_values()
    pad_more()
    pad_lit()
    for pf in PLATFORMS:
        for lang in LANGS:
            name = "controls %s %s" % (pf, lang)
            jump, run_, walk, fire = (("прыжок", "бег", "ходьба", "огонь") if lang == "ru" else
                                      ("jump", "run", "walk", "fire"))
            quick = "быстрое меню" if lang == "ru" else "quick menu"
            kept = ("держит приставка: " if lang == "ru" else "kept by the console: ") + quick
            # A (the 5th row): Right gives it B's, X back; down to F6 (kept:
            # Right and A do nothing there: each alone would give it another
            # button, Left after them would give F6 back); down to the stick's rows
            steps = [("sleep", 2.5), "y wait:900 a wait:900", "down wait:150 " * 4, "right wait:400",
                     "x wait:400", "down wait:150 " * 16, "right wait:400 a wait:400",
                     "down wait:150 " * 6]
            log, _ = run(pf, lang, steps, games={"pad": PAD_GAME}, tag="pad-%s-%s" % (pf, lang))
            rows = dict(re.findall(r"\] D controls: kept (\w+): (.*)", log))
            rows_seq = re.findall(r"\] D controls: action (\w+): (.*)", log)
            caps = re.findall(r"\] D controls: caption (.*?): (.*) \((\d+) lines of (\d+): (.*)\)$", log, re.M)
            values = re.findall(r"\] D controls: value (\w+): (.*)", log)
            expect(name + ": the rows' actions the game's", ("a", jump) in rows_seq and ("b", run_) in rows_seq and
                   ("x", fire) in rows_seq, str(rows_seq[:8]))
            expect(name + ": no actions in the list: a stick's group its name alone",
                   re.search(r"controls: group lstick: (Левый стик|Left stick)$", log, re.M), "a group with more")
            # a change at once in the row and in the caption, X back
            a_rows = [t for r, t in rows_seq if r == "a"]
            expect(name + ": a change gives the row the other action at once, X back", a_rows[:3] == [jump, run_, jump],
                   str(a_rows))
            a_caps = [t for n, t, *_ in caps if n == "A"]
            expect(name + ": ...and in the caption", a_caps[:3] == [jump, run_, jump], str(a_caps))
            # the value: shown, with the arrows in focus, marked when changed
            a_vals = [v for b, v in values if b == "a"]
            want = ["A, shown", "A, in focus", "changed B, in focus", "A, in focus", "A, shown"]
            expect(name + ": the value always, the arrows in focus, the dot when changed", a_vals[:5] == want,
                   str(a_vals[:6]))
            # bare_app's own: grey rows, nothing changes them, the caption says so
            expect(name + ": F5 and F6 rows of the console's", "f6" in rows and rows["f6"] == quick and "f5" in rows,
                   str({k: rows.get(k) for k in ("f5", "f6")}))
            f6 = [(t, l) for n, t, l, *_ in caps if n == "F6"]
            expect(name + ": F6's caption: kept by the console, grey", f6 and f6[0][0] == kept + " (grey)",
                   str(f6[:1]))
            conf = os.path.join(WORK, "pad-%s-%s" % (pf, lang), "bare_app.conf")
            controls = re.findall(r"(?m)^controls\.[^=]*=(.*)$", open(conf).read()) if os.path.exists(conf) else []
            expect(name + ": Right and A on F6 change nothing", not [v for b, v in values if b in ("f5", "f6")] and
                   [t for r, t in rows_seq if r == "f6"] == [kept_quick_action(lang)] and not any(re.search(r"\bf[56]=", c) for c in controls),
                   "%s %s" % ([v for b, v in values if b == "f6"], controls))
            # a button without an action: said so, grey
            y_caps = [t for n, t, *_ in caps if n == "Y"]
            expect(name + ": no action labelled: said so", y_caps[:1] == [("действие не подписано" if lang == "ru" else
                                                                         "no action labelled") + " (grey)"], str(y_caps))
            focus = re.findall(r"\] D padmap: focus (\w+)", log)
            expect(name + ": the row in focus lit", "a" in focus and "up" in focus, str(focus[:8]))
            expect(name + ": a stick's rows light the stick", "lstick" in focus, str(focus[-6:]))
            look = "ogu" if pf == "pc-wide" else "oga"
            expect(name + ": the platform's device", re.search(r"padmap: %s \(" % look, log), look)
            expect(name + ": its sticks drawn", ("control rstick" in log) == (look == "ogu") and
                   "padmap: control lstick " in log, look)
            # one stick on the GO Ultra's: the right one not drawn
            log, _ = run(pf, lang, ["lx=0 ly=0", ("sleep", 2.5), "y wait:900 a wait:900"],
                         games={"pad": PAD_GAME}, tag="pad1-%s-%s" % (pf, lang), env_extra={"BARE_APP_DEVICE": "ogu"})
            expect(name + ": one stick: the right one not drawn", "control lstick " in log and
                   "control rstick" not in log, "rstick drawn")
        # every row of long labels whole in the caption (the check), broken at
        # spaces; [labels] alone in Russian; one too long: said
        log, _ = run(pf, "ru", [("sleep", 2.5), ("ctl", "options Full Pad", 1.2), "a wait:1000",
                                "down wait:120 " * 30], games={"full": PAD_FULL}, tag="padfull-%s" % pf)
        caps = re.findall(r"\] D controls: caption (.*?): (.*) \((\d+) lines of (\d+): (.*)\)$", log, re.M)
        expect("controls %s: every long action whole in the caption" % pf,
               len(caps) >= 20 and all(0 < int(n) <= int(m) for _, _, n, m, _ in caps if _),
               str([c for c in caps if not 0 < int(c[2]) <= int(c[3])][:3]))
        log, _ = run(pf, "ru", [("sleep", 2.5), ("ctl", "options Bracket Pad", 1.2), "a wait:1000", "down wait:150 " * 5],
                     games={"br": PAD_BRACKET}, tag="padbr-%s" % pf)
        b = [ls for n, t, k, m, ls in re.findall(
            r"\] D controls: caption (.*?): (.*) \((\d+) lines of (\d+): (.*)\)$", log, re.M) if n == "B"]
        expect("controls %s: a caption broken at spaces, whole" % pf,
               b and " | " in b[-1] and not re.search(r"\| [,)]", b[-1]) and "назад" in b[-1], str(b[-1:]))
        log, _ = run(pf, "ru", [("sleep", 2.5), ("ctl", "options English Pad", 1.2), "a wait:1000", "down wait:150 " * 22],
                     games={"en": PAD_EN_ONLY}, tag="paden-%s" % pf)
        expect("controls %s ru: [labels] only: shown in Russian" % pf,
               "a: jump high" in re.findall(r"\] D controls: action (a: .*)", log) and
               re.search(r"caption (Левый стик): walk around", log), str(re.findall(r"\] D controls: action (.*)", log)[:6]))
        log, _ = run(pf, "ru", [("sleep", 2.5), ("ctl", "options Long Pad", 1.2), "a wait:1000", "down wait:150 " * 5],
                     games={"long": PAD_TOO_LONG}, tag="padlong-%s" % pf,
                     allow=("the controls' caption", "a text cut"))
        said = re.findall(r"\] W ui-check: (.*the controls' caption.*)", log)
        expect("controls %s: an action too long for the caption said" % pf,
               any("would cut" in s for s in said) and any("caption cut" in s for s in said), str(said[:2]))
    devices_drawn()


# ---- 3b. the controls of every game of the repository ---------------------------
#
# Each recipe of the SDK's games (wine.ini, game.ini; the GO Advance's
# overlay-oga ones too) and the port's Pirates!, and the built-in ones:
#   - read here: every button of the GO Ultra and the GO Advance that does
#     something in the game (by its recipe: [keys] and bare_app_wine's
#     defaults, game.ini's gamepad/keys; F5 and F6, L2 and R2 of "volume =
#     triggers" are bare_app's) has an action in [labels] and [labels.ru],
#     a button that does nothing has none, a stick says what it does
#     (EXCEPT: the ones no source says, each with why);
#   - run: its controls opened, every row walked down, on both grids, both
#     languages, its own device and an external pad's: the check (uicheck)
#     fails on a caption that would cut an action, a row's name cut; the
#     built-in ones show an action on every row of a button they use.

SDK_GAMES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "games")
SRC_GAMES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "games")
DEVICE_BUTTONS = ["up", "down", "left", "right", "a", "b", "x", "y", "l1", "r1", "l2", "r2",
                  "f1", "f2", "f3", "f4", "f5", "f6"]
# a button whose action no source tells (games/*/README.md, the recipe's
# comments, docs/game-controls-audit-2026-11-20.md): left without one
EXCEPT = {}
for _b in ("l1", "r1", "l2", "r2", "f3", "f4", "up", "down", "left", "right"):
    EXCEPT[("bardstale", _b)] = ("the game's own pad (LB RB LT RT, L3 R3, its D-pad): what the game does with "
                                 "them no source says")
for _b in ("up", "down", "left", "right"):
    EXCEPT[("pop", _b)] = ("the arrow keys: the audit (6.14) found they do not move its menus; what they do in "
                           "play no source says")
for _g in ("monkey1", "monkey2", "monkey3", "monkey4", "monkey5"):
    EXCEPT[(_g, "x")] = "Enter: what it does in the game no source says (the audit's 6.13: \"Enter\")"
EXCEPT[("nfsmw", "rstick")] = "the mouse: what the game does with it no source says"
EXCEPT[("syberia", "rstick")] = ("the mouse wheel (bare_app_wine's default): whether the game uses it no source "
                                 "says (the audit's SYB-3: to be tried by hand)")
# what a built-in game's button does (its game_def's label()): those it
# leaves alone (Doom: ports/doom/doom_main.c key_for() has no key for X, L1)
BUILTIN_NONE = {"doom": {"x", "l1"}, "homm3": set(), "halflife": set()}


# a label that is a key's or a mouse button's name, not what it does (the
# review of round 3: Monkey Island's "Enter", "Space")
KEY_NAMES = {"enter", "esc", "escape", "space", "пробел", "tab", "backspace", "shift", "ctrl", "alt", "click", "клик",
             "right click", "правый клик", "left click", "левый клик", "mouse", "мышь", "gamepad", "геймпад"} | \
    {"f%d" % i for i in range(1, 25)}
# ...where no source tells more than the click (the audit's tables)
KEY_OK = {("hota", "a"): "a strategy played by the mouse: the click is its action (the audit's 6.11)",
          ("daemonica", "a"): "played with the mouse: the click is its action (the audit's 6.17)",
          ("pirates", "a"): "the audit's 6.10: the click", ("pirates", "y"): "the audit's 6.10: the right click",
          ("neighbours", "y"): "the audit's 6.8: the right click", ("neighbours2", "y"): "the audit's 6.8: the right click"}
for _g in ("monkey1", "monkey2", "monkey3", "monkey4", "monkey5"):
    KEY_OK[(_g, "y")] = "the audit's 6.13: the right click"


def key_named(t):
    """t is a key's name, or starts with a keyboard key's ("Enter (save...)")"""
    low = t.strip().lower()
    if low in KEY_NAMES:
        return True
    # a keyboard key's name, then its explanation: "Enter (save...)", "Ctrl: one off"
    m = re.match(r"([a-zа-я0-9]+)(\s*\(|:|\+)", low)
    return bool(m) and m.group(1) in KEY_NAMES - {"клик", "click", "mouse", "мышь", "gamepad", "геймпад"}


def ini_sections(text):
    """{section: {key: value}}: comments at a line's start or after a blank"""
    out, sec = {}, ""
    for line in text.splitlines():
        s = line.strip()
        if not s or s[0] in ";#":
            continue
        if s.startswith("["):
            sec = s.strip("[]").strip().lower()
            continue
        if "=" in s:
            k, v = s.split("=", 1)
            v = re.split(r"\s[;#]", v)[0].strip()
            out.setdefault(sec, {})[k.strip().lower()] = v
    return out


def wine_defaults():
    with open(os.path.join(SRC_GAMES, "wine_defaults.h")) as f:
        return dict(re.findall(r'\{ "(\w+)", "(\w+)" \}', f.read()))


def pairs(v):
    return {k.strip().lower(): x.strip() for k, x in (p.split("=", 1) for p in v.split(",") if "=" in p)}


def recipe_actions(path, text):
    """the controls of a recipe that do something in the game, the ones
    bare_app keeps"""
    d = ini_sections(text)
    top = d.get("", {})
    wine = path.endswith("wine.ini")
    keys = d.get("keys", {}) if wine else {}
    minimize = (top.get("minimize") or "f5").lower()
    trig = top.get("volume", "").lower() == "triggers" or top.get("volume_triggers", "").lower() in ("yes", "1", "true")
    kept = {minimize, "f6"} | ({"l2", "r2"} if trig else set())
    acts = set()
    if wine:
        dflt = wine_defaults()
        dpad = keys.get("dpad", "arrows").lower()
        for b in DEVICE_BUTTONS:
            if b in kept:
                continue
            if b in ("up", "down", "left", "right") and b not in keys and dpad in ("mouse", "scroll", "pad"):
                acts.add(b)
                continue
            if b in ("up", "down", "left", "right") and dpad == "none" and b not in keys:
                continue
            v = keys.get(b, dflt.get(b, "none")).lower()
            if v and v != "none":
                acts.add(b)
        for s in ("stick", "rstick"):
            if keys.get(s, dflt.get(s, "none")).lower() != "none":
                acts.add(s)
    else:
        pad, kb = pairs(top.get("gamepad", "")), pairs(top.get("keys", ""))
        for b in DEVICE_BUTTONS:
            if b in kept:
                continue
            if pad.get(b, "").lower() != "none" or b in kb:
                acts.add(b)
        acts |= {"stick", "rstick"}
    return acts, kept, d.get("labels", {}), d.get("labels.ru", {})


def recipe_files():
    import glob
    out = []
    for ini in sorted(glob.glob(os.path.join(SDK_GAMES, "*", "overlay*", "*.ini"))):
        game = os.path.basename(os.path.dirname(os.path.dirname(ini)))
        oga = os.path.basename(os.path.dirname(ini)) == "overlay-oga"
        out.append((game, oga, ini))
    out.append(("pirates", False, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "ports", "wine",
                                               "wine.ini")))
    return out


def label_audit():
    """every recipe's buttons against its labels: a line a recipe"""
    table = []
    for game, oga, ini in recipe_files():
        with open(ini, encoding="utf-8", errors="replace") as f:
            acts, kept, en, ru = recipe_actions(ini, f.read())
        if oga:
            acts.discard("rstick")	# the GO Advance has one stick
        name = game + (" (GO Advance)" if oga else "")
        missing = sorted(c for c in acts if not (en.get(c) and ru.get(c)) and (game, c) not in EXCEPT)
        excused = sorted(c for c in acts if not (en.get(c) and ru.get(c)) and (game, c) in EXCEPT)
        stale = sorted(c for c in set(en) | set(ru) if c in DEVICE_BUTTONS + ["stick", "rstick"] and c not in acts)
        unused = sorted((game, c) for (g, c) in EXCEPT if g == game and c in acts and en.get(c) and ru.get(c))
        labelled = sum(1 for c in acts if en.get(c) and ru.get(c))
        table.append((name, labelled, len(acts), excused))
        expect("labels %s: every control with an action in both languages" % name, not missing, str(missing))
        expect("labels %s: none for a control that does nothing" % name, not stale, str(stale))
        expect("labels %s: no exception for a control labelled" % name, not unused, str(unused))
        keys = sorted("%s=%s" % (c, t) for lab in (en, ru) for c, t in lab.items()
                      if c in acts and key_named(t) and (game, c) not in KEY_OK)
        expect("labels %s: an action, not a key's name" % name, not keys, str(keys))
    print("labels: game, labelled / with an action, left without (EXCEPT)")
    for name, n, m, ex in table:
        print("  %-28s %2d / %2d  %s" % (name, n, m, " ".join(ex)))
    # Half-Life's presets: every command they bind is one bare_app names
    with open(os.path.join(SRC_GAMES, "halflife.c"), encoding="utf-8") as f:
        named = {c.lower() for c in re.findall(r'\{ "([^"]+)", S_HL_\w+ \}', f.read())}
    import glob
    for cfg in sorted(glob.glob(os.path.join(SDK_GAMES, "..", "board", "common", "buildroot", "package", "xash3d-fwgs",
                                             "gamepad", "*.cfg"))):
        with open(cfg) as f:
            cmds = re.findall(r'^bind "[^"]+" "([^"]+)"', f.read(), re.M)
        unnamed = sorted({c for c in cmds if c.lower() not in named})
        expect("labels halflife %s: every command named" % os.path.basename(cfg), cmds and not unnamed, str(unnamed))


def recipes():
    label_audit()
    wine, native = {}, {}
    for game, oga, ini in recipe_files():
        text = open(ini, encoding="utf-8", errors="replace").read()
        folder = game + ("-oga" if oga else "")
        if oga:	# a menu entry of its own
            text = re.sub(r"(?m)^name\s*=\s*(.*)$", r"name = \1 (OGA)", text, count=1)
        (wine if ini.endswith("wine.ini") else native)[folder] = text
    if not wine:
        expect("recipes: the SDK's games found", False, SDK_GAMES)
        return
    folders = sorted(wine) + sorted(native) + ["doom", "homm3", "halflife"]
    from concurrent.futures import ThreadPoolExecutor

    def one(case):
        pf, lang, device = case
        steps = [("sleep", 2.0)]
        for f in folders:
            steps += [("ctl", "options %s" % f, 1.0), "a wait:900", "down wait:50 " * 32,
                      ("ctl", "back", 0.4), ("ctl", "back", 0.6)]
        tag = "recipes-%s-%s-%s" % (pf, lang, device or "own")
        log, _ = run(pf, lang, steps, tag=tag, wine_ini=wine, native_ini=native,
                     env_extra={"BARE_APP_DEVICE": device} if device else None)
        opened = len(re.findall(r"\] D padmap: \w+ \(.*\)$", log, re.M))
        expect("recipes %s %s %s: the controls of every game opened" % (pf, lang, device or "own device"),
               opened >= len(folders) - 3, "%d of %d" % (opened, len(folders)))
        # the built-in ones: an action on each row of a button they use
        for g in ("doom", "homm3", "halflife"):
            if "options %s: no such game" % g in log:
                print("recipes %s %s %s: %s not in this build" % (pf, lang, device or "own", g), flush=True)
                continue
            at = log.find("] D controls: of %s: " % g)
            end = log.find("] D controls: of ", at + 1)
            part = log[at:end if end >= 0 else len(log)] if at >= 0 else ""
            rows = dict(re.findall(r"\] D controls: action (\w+): (.*)", part))
            empty = sorted(r for r, t in rows.items() if not t and r not in BUILTIN_NONE[g] and r in DEVICE_BUTTONS
                           and r not in ("f5", "f6"))
            extra = sorted(r for r, t in rows.items() if t and r in BUILTIN_NONE[g])
            expect("recipes %s %s %s: %s's rows each with its action" % (pf, lang, device or "own", g),
                   rows and not empty and not extra, "%d rows, none: %s, unwanted: %s" % (len(rows), empty, extra))
    cases = [(pf, lang, device) for pf in PLATFORMS for lang in LANGS for device in (None, "pad")]
    with ThreadPoolExecutor(max_workers=4) as pool:
        list(pool.map(one, cases))


# ---- 4. the library's covers ------------------------------------------------------

def covers():
    from PIL import Image
    import io
    games, colour = {}, {}
    for i in range(30):
        c = (30 + 7 * i, 90 + (i * 37) % 120, 200 - 5 * i)
        im = Image.new("RGB", (240, 240), c)
        buf = io.BytesIO()
        im.save(buf, "PNG")
        games["g%02d" % i] = ("name = Game %02d\nexe = @FAKE@\n" % i, buf.getvalue())
        colour["Game %02d" % i] = c
    # one too big to decode in a frame: its tile keeps its title (B-2's
    # review 15); one whose path is longer than 255 characters
    big = io.BytesIO()
    Image.new("RGB", (3000, 3000), (250, 10, 10)).save(big, "PNG")
    games["huge"] = ("name = Huge Cover\nexe = @FAKE@\n", big.getvalue())
    long_png = io.BytesIO()
    Image.new("RGB", (240, 240), (10, 250, 10)).save(long_png, "PNG")
    # a cover where game.ini says: a path of any length (more than 255 characters)
    deep = os.path.join(WORK, "d" * 120, "e" * 120, "cover.png")
    os.makedirs(os.path.dirname(deep), exist_ok=True)
    with open(deep, "wb") as f:
        f.write(long_png.getvalue())
    games["longpath"] = ("name = Long Path\nexe = @FAKE@\ncover = %s\n" % deep, None)
    wine = None
    colour["Long Path"] = (10, 250, 10)
    for pf in PLATFORMS:
        name = "covers %s" % pf
        steps = [("sleep", 3.0), "right wait:100 " * 11, "a wait:3500"]
        for _ in range(2):
            steps += ["down wait:250 " * 8, "up wait:250 " * 8]
        log, _ = run(pf, "en", steps, games=games, env_extra={"BARE_APP_FRAME_LOG": "1"}, tag="covers-" + pf,
                     wine=wine)
        made = re.findall(r"\] D covers: made (\S+)", log)
        # from the first press of Down on: the library scrolls
        at = log.find("D view: down down")
        later = re.findall(r"\] I decode: \d+ us", log[at:]) if at >= 0 else ["(never scrolled)"]
        per = {}
        for d in made:
            per[d] = per.get(d, 0) + 1
        expect(name + ": no cover decoded while the library scrolls", not later, "%d decodes then" % len(later))
        expect(name + ": all 31 made", len(per) == 31, "%d covers" % len(per))
        # home is built at the start, and again when the games' scan comes:
        # a cover made once for a size (it changed: made again)
        home_made = [p for p, n in per.items() if n > 2]
        expect(name + ": none made more than once a size", not home_made, str(home_made[:3]))
        expect(name + ": the huge one not decoded", "3000x3000, more than 1024 a side" in log and
               not any("huge" in p for p in per), "decoded or not said")
        expect(name + ": the long path made", any(len(p) > 255 for p in per), "not made")
        shown = re.findall(r"\] D home: cover of (.+?): ([0-9a-f]{6}), its title (\w+)", log)
        expect(name + ": under a cover no title, no play sign", shown and all(h == "hidden" for _, _, h in shown),
               str([x for x in shown if x[2] != "hidden"][:3]))
        shown = [(t, c) for t, c, _ in shown]
        wrong = [(t, c) for t, c in shown if t in colour and
                 max(abs(int(c[k * 2:k * 2 + 2], 16) - colour[t][k]) for k in range(3)) > 3]
        expect(name + ": each tile its own game's cover", shown and not wrong,
               "%d shown, wrong: %s" % (len(shown), wrong[:3]))
    # a cover changed on the card: made again (its file's time and size), not
    # every cover each time home is built (B-2's review 15)
    def change():
        im = Image.new("RGB", (240, 240), (250, 250, 0))
        im.save(os.path.join(WORK, "covers-change", "games", "g00", "cover.png"))
    log, _ = run("pc-mem", "en", [("sleep", 3.0), ("call", change), ("ctl", "reload", 2.5)],
                 games={"g00": games["g00"], "g01": games["g01"]}, tag="covers-change")
    shown = re.findall(r"\] D home: cover of Game 00: ([0-9a-f]{6})", log)
    expect("covers: a cover changed on the card made again", shown[:1] == ["%02x%02x%02x" % colour["Game 00"]] and
           shown[-1:] == ["fafa00"], str(shown))
    made01 = re.findall(r"\] D covers: made \S*/g01/cover.png", log)
    expect("covers: one not changed not made again", len(made01) == 1, "%d" % len(made01))


for part in PARTS:
    globals()[part]()
if not os.environ.get("UI_WIDGETS_KEEP"):
    shutil.rmtree(WORK, ignore_errors=True)
if failures:
    print("\n".join("FAIL " + f for f in failures))
    sys.exit(1)
print("ok")
