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
  3. the controls' drawing (B7): each control's label is the game's action
     of the button it gives ([labels] / [labels.ru]), a change of a row
     changes its label at once and X puts it back, the control of the row
     in focus is lit; one stick: the Go Advance's shape;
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
    # the device with labels as large as the user asked (round 2's c290:
    # the drawing's parts never below 0.58 of its width, the GO Ultra's 299
    # px of 515 as accepted; a pad, its grips, is as tall as the bands let
    # it be: 0.56 of the width): 0.55 at least
    narrow = [(int(b) - int(a) + 1, int(y) - int(x) + 1) for a, b, x, y in re.findall(
        r"\] D padmap: the device (-?\d+)\.\.(-?\d+) x -?\d+\.\.-?\d+ in (-?\d+)\.\.(-?\d+), labels", log)
        if int(b) - int(a) + 1 < 0.55 * (int(y) - int(x) + 1)]
    if narrow:
        failures.append("%s %s %s: the device narrower than 0.55 of the drawing: %s" % (tag, platform, lang, narrow[:3]))
        print("%-72s FAIL: the device narrower than 0.55: %s" % (tag, narrow[:3]), flush=True)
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


# ---- 3. the controls' drawing ---------------------------------------------------

PAD_GAME = ("name = Pad Game\nexe = @FAKE@\n[labels]\na = jump\nb = run\nx = fire\nstick = walk\n"
            "[labels.ru]\na = прыжок\nb = бег\nx = огонь\nstick = ходьба\n")


# every button labelled, long labels, a long word: the drawing on the big
# screen keeps every label within its place, breaks lines between words only
# (the check, uicheck: "a drawn text ..."); a game with [labels] only shows
# them in Russian too (B-2's review 16)
PAD_FULL = ("name = Full Pad\nexe = @FAKE@\n[labels.ru]\n" +
            "".join("%s = %s\n" % (b, t) for b, t in (
                ("up", "вперёд"), ("down", "назад"), ("left", "шаг влево"), ("right", "шаг вправо"),
                ("a", "открыть дверь"), ("b", "бег"), ("x", "огонь основным оружием"), ("y", "карта местности"),
                ("l1", "стрейф и прицел"), ("r1", "огонь"), ("l2", "граната"), ("r2", "сменить оружие"),
                ("select", "журнал заданий"), ("start", "главное меню игры"), ("f1", "меню"),
                ("f2", "быстрая загрузка (в море)"), ("f3", "быстрая запись (в море)"), ("f4", "карта"),
                ("stick", "ходьба и бег"), ("rstick", "поворот камеры, обзор и прицеливание"),
                ("menu", "суперкалифраджилистикэкспиалидоцио"))))
PAD_EN_ONLY = "name = English Pad\nexe = @FAKE@\n[labels]\na = jump high\nb = run fast\nstick = walk around\n"
# a label of Doom's kind: LVGL would break it after the bracket (", назад"
# starting a line); the drawing breaks it at a space (B-2's recheck)
PAD_BRACKET = ("name = Bracket Pad\nexe = @FAKE@\n[labels.ru]\na = открыть, выбор\n"
               "b = бег (крестовиной), назад\nx = огонь\nstick = ходьба, шаг в сторону\n")


def pad_spacing(log, name):
    """the labels of a column as last drawn (the check's "label" lines): a
    gap between two labels larger than between the lines of one (B-2's
    recheck: "прошлое / оружие" reads as one label), and the longest label
    whole in three lines when two do not hold it"""
    last = {}
    for ctl, side, y1, y2, lines, pitch, cut in re.findall(
            r"\] D padmap: label (\w+): (left|right|top|bottom) (-?\d+)\.\.(-?\d+), (\d) lines (\d+) px apart(, cut)?",
            log):
        last[ctl] = (side, int(y1), int(y2), int(lines), int(pitch), bool(cut))
    worst = None
    for side in ("left", "right"):
        col = sorted((v[1], v[2], v[3], v[4], k) for k, v in last.items() if v[0] == side)
        for (a1, a2, al, ap, ak), (b1, b2, bl, bp, bk) in zip(col, col[1:]):
            gap = b1 - a2 - 1
            line_h = (a2 - a1 + 1) // al
            # the drawn distance between two labels' lines against the
            # pitch inside one: the gap plus what the tighter lines leave
            between = gap + (line_h - ap) * (al - 1) // 2 + (line_h - bp) * (bl - 1) // 2 + line_h
            inside = min([p for _, _, l, p, _ in col if l > 1] or [line_h])
            if worst is None or between - inside < worst[0]:
                worst = (between - inside, ak, bk, gap)
    print("controls drawing %s: the nearest two labels %s px farther apart than the lines of one (%s, %s; "
          "gap %s px)" % ((name,) + (worst or (None, None, None, None))))
    expect("controls drawing %s: labels apart more than the lines of one" % name,
           last and worst is not None and worst[0] >= 6, str(worst))
    # a label cut only when three lines of its width do not hold it (the
    # drawing says so of each one cut: its width measured as it fits them)
    early = re.findall(r"\] D padmap: label (\w+): \w+ -?\d+\.\.-?\d+, (\d) lines \d+ px apart, cut, three lines would "
                       r"hold it", log[log.rfind("D padmap: the device "):])
    expect("controls drawing %s: a label cut only when three lines do not hold it" % name, last and not early, str(early))


def devices_drawn():
    """each description as the drawing read it (the controls it logs) is the
    one tests/devices.py reads; the letters on the controls in their
    middle (within a pixel), all of a shape or none; no leader across a
    control, short of its own or across another (uicheck: every run)"""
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
                # PC: every button there (the power key not drawn: hidden)
                drawn_want = {k: v for k, v in want.items()}
                same = set(got) == set(drawn_want) and all(
                    got[k][0] == drawn_want[k][0] and max(abs(got[k][i] - drawn_want[k][i]) for i in range(1, 5)) < 0.06
                    for k in got)
                expect(name + ": drawn as its description says", same and not bad,
                       "%s / %s" % (sorted(set(got) ^ set(drawn_want)), bad[:2]))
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


def last_layout(log):
    """the drawing's last arrangement: {ctl: (side, y1, text box, group or
    None)}, its leaders' names ("x", "of face")"""
    at = log.rfind("D padmap: the device ")
    part = log[at:] if at >= 0 else ""
    labels = {}
    for ctl, side, y1, group, x1, ty1, x2, ty2 in re.findall(
            r"\] D padmap: label (\w+): (\w+) (-?\d+)\.\.-?\d+, .*?(?:, a row of (\w+))?; text (-?\d+),(-?\d+)\.\."
            r"(-?\d+),(-?\d+)", part):
        labels[ctl] = (side, int(y1), (int(x1), int(ty1), int(x2), int(ty2)), group or None)
    leaders = re.findall(r"\] D padmap: leader ((?:of )?\w+): ", part)
    return labels, leaders


def accent_in(ppm, box):
    """pixels of the accent colour (0x31c6ff, its anti-aliased edges) in box
    of the screen's PPM"""
    with open(ppm, "rb") as f:
        data = f.read()
    head = data.split(b"\n", 3)
    w, h = (int(v) for v in head[1].split())
    pix = head[3]
    x1, y1, x2, y2 = box
    n = 0
    for y in range(max(y1, 0), min(y2 + 1, h)):
        for x in range(max(x1, 0), min(x2 + 1, w)):
            r, g, b = pix[(y * w + x) * 3:(y * w + x) * 3 + 3]
            n += b > 170 and g > 120 and r < 110
    return n


def pad_groups():
    """the D-pad and the face buttons labelled as blocks (round 2's console,
    run 3: "group = NAME: ID... side=..." of the description): a block at
    its side, a row a control with an action in the description's order (X
    Y A B), none for one without; one leader a block, none of a row's own;
    the row in focus lit with its control (the screen at the exit: the
    accent in that row's text, in no other row's)"""
    for lang in LANGS:
        name = "controls blocks pc-wide %s" % lang
        log, _ = run("pc-wide", lang, [("sleep", 2.5), "y wait:900 a wait:1200", "down wait:150 " * 4 + "wait:400"],
                     games={"pad": PAD_GAME}, tag="groups-%s" % lang, shot=True)
        labels, leaders = last_layout(log)
        face = [k for k, v in sorted(labels.items(), key=lambda kv: kv[1][1]) if v[3] == "face"]
        expect(name + ": the face buttons' rows those with an action, X Y A B", face == ["x", "a", "b"], str(face))
        expect(name + ": no D-pad's block (no action)", not any(v[3] == "dpad" for v in labels.values()),
               str(labels))
        expect(name + ": one leader a block", leaders.count("of face") == 1 and
               not any(l in ("x", "y", "a", "b") for l in leaders), str(leaders))
        focus = re.findall(r"\] D padmap: focus (\w+)", log)
        lit = focus[-1] if focus else None
        ppm = os.path.join(WORK, "groups-%s" % lang, "shot.ppm")
        ok = lit in face and os.path.exists(ppm)
        counts = {k: accent_in(ppm, labels[k][2]) for k in face} if ok else {}
        expect(name + ": the row in focus lit, no other", ok and counts[lit] >= 5 and
               all(v == 0 for k, v in counts.items() if k != lit), "%s %s" % (lit, counts))
    # the built-in Doom's long labels (round 2's c290: the device large all
    # the same; run() checks its width)
    log, _ = run("pc-wide", "ru", [("sleep", 2.5), ("ctl", "options doom", 1.2), "a wait:1200"], tag="groups-doom")
    expect("controls blocks doom: the device drawn with labels", re.search(r"padmap: the device .*, labels$", log, re.M),
           "no drawing")
    log, _ = run("pc-wide", "ru", [("sleep", 2.5), ("ctl", "options Full Pad", 1.2), "a wait:1200"],
                 games={"full": PAD_FULL}, tag="groups-pad", env_extra={"BARE_APP_DEVICE": "pad"})
    labels, leaders = last_layout(log)
    for group, side, want in (("dpad", "left", ["up", "down", "left", "right"]), ("face", "right", ["x", "y", "a", "b"])):
        rows = [k for k, v in sorted(labels.items(), key=lambda kv: kv[1][1]) if v[3] == group]
        expect("controls blocks pad: %s's rows in its order at the %s" % (group, side),
               rows == want and all(labels[k][0] == side for k in rows), str(rows))
        expect("controls blocks pad: %s's one leader" % group, leaders.count("of " + group) == 1, str(leaders))


def pad():
    pad_groups()
    for pf in PLATFORMS:
        for lang in LANGS:
            log, _ = run(pf, lang, [("sleep", 2.5), ("ctl", "options Full Pad", 1.2), "a wait:1000",
                                    "down wait:120 " * 30], games={"full": PAD_FULL}, tag="padfull-%s-%s" % (pf, lang))
            labels = [l for l in re.findall(r"\] D padmap: (.*)", log) if re.match(r"\w+ = \S", l)]
            if lang == "ru":	# its labels are Russian ones only
                expect("controls drawing %s ru: every control labelled" % pf, len(set(labels)) >= 20,
                       str(len(set(labels))))
            if pf == "pc-wide" and lang == "ru":	# labels on the big screen; its labels are Russian
                pad_spacing(log, "%s %s" % (pf, lang))
        log, _ = run(pf, "ru", [("sleep", 2.5), ("ctl", "options Bracket Pad", 1.2), "a wait:1000", "down wait:300"],
                     games={"br": PAD_BRACKET}, tag="padbr-%s" % pf)
        if pf == "pc-wide":	# the check: no line of a label starts with ","
            shown = re.findall(r"\] D padmap: label b: \w+ -?\d+\.\.-?\d+, (\d) lines \d+ px apart(, cut)?", log)
            expect("controls drawing %s ru: a label broken at spaces, whole" % pf,
                   shown and int(shown[-1][0]) >= 2 and not shown[-1][1], str(shown[-1:]))
        log, _ = run(pf, "ru", [("sleep", 2.5), ("ctl", "options English Pad", 1.2), "a wait:1000"],
                     games={"en": PAD_EN_ONLY}, tag="paden-%s" % pf)
        labels = re.findall(r"\] D padmap: (.*)", log)
        expect("controls drawing %s ru: [labels] only: shown in Russian" % pf,
               "a = jump high" in labels and "lstick = walk around" in labels, str(labels[:6]))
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
            # the platform's device (pc-wide: the GO Ultra's, pc-mem: the Go Advance's, one stick)
            look = "ogu" if pf == "pc-wide" else "oga"
            expect(name + ": the platform's device", any(l.startswith(look + " (") for l in labels), str(labels[:2]))
            expect(name + ": its sticks drawn", ("control rstick" in log) == (look == "ogu") and
                   "padmap: control lstick " in log, look)
            expect(name + ": labels beside it on the big screen only",
                   any(("labels" if pf == "pc-wide" else "no labels") == l.split(", ")[-1] for l in labels
                       if l.startswith(look + " (")), str(labels[:2]))
            # one stick on the GO Ultra's: the right one not drawn
            log, _ = run(pf, lang, ["lx=0 ly=0", ("sleep", 2.5), "y wait:900 a wait:900"],
                         games={"pad": PAD_GAME}, tag="pad1-%s-%s" % (pf, lang), env_extra={"BARE_APP_DEVICE": "ogu"})
            expect(name + ": one stick: the right one not drawn", "control lstick " in log and
                   "control rstick" not in log, "rstick drawn")
    devices_drawn()


# ---- 3b. the controls of every game of the repository ---------------------------
#
# Each recipe of the SDK's games (wine.ini, game.ini) and the port's Pirates!
# as a game of its own, and the built-in ones: its controls opened, every row
# walked down, on both grids and in both languages; the check (uicheck) fails
# on a row's name cut, a drawn label out of its place or broken in a word
# (B-2's review 4: the list's names are never cut, a label is in two lines
# before its dots)

SDK_GAMES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "games")


def recipes():
    import glob
    wine, native = {}, {}
    for ini in sorted(glob.glob(os.path.join(SDK_GAMES, "*", "overlay", "*.ini")) +
                      [os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "ports", "wine", "wine.ini")]):
        folder = os.path.basename(os.path.dirname(os.path.dirname(ini))) if "/overlay/" in ini else "pirates"
        text = open(ini, encoding="utf-8", errors="replace").read()
        (wine if ini.endswith("wine.ini") else native)[folder] = text
    if not wine:
        expect("recipes: the SDK's games found", False, SDK_GAMES)
        return
    folders = sorted(wine) + sorted(native) + ["doom", "homm3", "halflife"]
    # the platform's device and an external pad's, both grids, both
    # languages: eight runs, four at a time (each its own work directory)
    from concurrent.futures import ThreadPoolExecutor

    def one(case):
        pf, lang, device = case
        steps = [("sleep", 2.0)]
        for f in folders:
            steps += [("ctl", "options %s" % f, 1.0), "a wait:900", "down wait:50 " * 32,
                      ("ctl", "back", 0.4), ("ctl", "back", 0.6)]
        log, _ = run(pf, lang, steps, tag="recipes-%s-%s-%s" % (pf, lang, device or "own"), wine_ini=wine,
                     native_ini=native, env_extra={"BARE_APP_DEVICE": device} if device else None)
        opened = len(re.findall(r"\] D padmap: \w+ \(.*\), (?:no )?labels", log))
        expect("recipes %s %s %s: the controls of every game opened" % (pf, lang, device or "own device"),
               opened >= len(folders) - 3, "%d of %d" % (opened, len(folders)))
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
