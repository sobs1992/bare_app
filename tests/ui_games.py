#!/usr/bin/env python3
"""
Settings > Games (round 2's run 2): every game with its size, its data and
deleting it (screens/settings_games.c, screens/options.c's data mode), on
copies in WORKDIR only: the games, the card, the memory are directories of
the test (BARE_APP_NATIVE_DIRS, BARE_APP_CARD_DIR, BARE_APP_DATA_DIR,
BARE_APP_CARD_STAMPS set to them: nothing falls back to a real disk).

The matrix (each through bare_app's own keys and its FIFO, -p pc-wide and
pc-mem, ru and en where the words matter; every run measured by uicheck):

  list     0 games: "No games on the card", no row; 1 game; 40 games with
           long names: every one a row, sizes "…" first and then each one
           (one at a time: BARE_APP_GAMES_COUNT_GAP_MS), by name until all
           are known, then the largest first; the focus stays on its game
           when the order changes; the space rows
  cache    opened again: nothing counted again; a game's folder changed:
           that one counted again; a card write (the stamp): all again;
           left while counting: stopped, the next time goes on
  delete   B and Cancel keep it; Delete: the folder gone, the row gone, the
           focus on the game in its place, home's games without it; A
           twice on Delete: one delete, nothing else done; a game running
           (minimised): refused with a window, still there; a folder that
           cannot be deleted: a window says why, it is counted again; the
           folder gone while the question is up: the question goes; deleted
           while the sizes are counted
  usb      the card with the computer: no games, the line says so

usage: ui_games.py BARE_APP FAKE_GAME WORKDIR [part...]
UI_GAMES_KEEP=1 keeps WORKDIR.
"""
import json
import os
import re
import shutil
import signal
import stat
import subprocess
import sys
import time

import uicheck

BARE_APP, FAKE, WORK = (os.path.abspath(a) for a in sys.argv[1:4])
PARTS = sys.argv[4:] or ["list", "cache", "delete", "usb", "guard", "restore", "partial", "stale", "power", "many", "saves"]
HERE = os.path.dirname(os.path.abspath(__file__))
failures = []


def expect(name, ok, detail=""):
    print("%-72s %s" % (name, "ok" if ok else "FAIL: " + str(detail)), flush=True)
    if not ok:
        failures.append("%s: %s" % (name, detail))


class Run:
    """one bare_app on copies: games {folder: (name, bytes)}"""

    def __init__(self, tag, games, pf="pc-wide", lang="ru", env=None):
        self.work = os.path.join(WORK, tag)
        shutil.rmtree(self.work, ignore_errors=True)
        self.card = os.path.join(self.work, "card")
        self.gdir = os.path.join(self.card, "games")
        self.data = os.path.join(self.work, "data")
        os.makedirs(self.gdir)
        os.makedirs(os.path.join(self.data, "saves"))
        os.makedirs(os.path.join(self.work, "home"))
        for folder, (name, size) in games.items():
            self.add(folder, name, size)
        self.stamp = os.path.join(self.work, "card-stamp")
        open(self.stamp, "w").close()
        e = dict(os.environ)
        e.update({"HOME": os.path.join(self.work, "home"), "BARE_APP_CONFIG": os.path.join(self.work, "conf"),
                  "BARE_APP_CTL": os.path.join(self.work, "ctl"), "BARE_APP_NATIVE_DIRS": self.gdir,
                  "BARE_APP_NATIVE_DATA": os.path.join(self.data, "saves"),
                  "BARE_APP_WINE_GAMES": os.path.join(self.work, "no-wine"), "BARE_APP_LANG": lang,
                  "BARE_APP_CARD_DIR": self.card, "BARE_APP_DATA_DIR": self.data,
                  "BARE_APP_CARD_STAMPS": self.stamp, "BARE_APP_RUN": os.path.join(self.work, "run")})
        e.update(uicheck.ENV)
        e.pop("BARE_APP_SHOT", None)
        e.update(env or {})
        self.env = e
        self.log_path = os.path.join(self.work, "log")
        self.p = subprocess.Popen([BARE_APP, "--platform", pf, "-v"], stdin=subprocess.PIPE,
                                  stdout=open(self.log_path, "w"), stderr=subprocess.STDOUT, env=e)
        for _ in range(100):
            if os.path.exists(e["BARE_APP_CTL"]):
                break
            time.sleep(0.05)
        time.sleep(1.2)

    def add(self, folder, name, size):
        d = os.path.join(self.gdir, folder)
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, "game.ini"), "w") as f:
            f.write("name = %s\nexe = %s\n" % (name, FAKE))
        with open(os.path.join(d, "data.bin"), "wb") as f:
            f.write(b"\0" * size)

    def ctl(self, line, wait=0.6):
        with open(self.env["BARE_APP_CTL"], "w") as f:
            f.write(line + "\n")
        time.sleep(wait)

    def key(self, words, wait=0.35):
        self.p.stdin.write((words + "\n").encode())
        self.p.stdin.flush()
        time.sleep(wait)

    def log(self):
        with open(self.log_path, errors="replace") as f:
            return f.read()

    def where(self):
        n = len(self.log())
        self.ctl("where", 0.4)
        found = re.findall(r"\] I where: (.*)", self.log()[n:])
        m = re.search(r'screen (-?\d+), focus (\d+)/(\d+) "(.*)", dialog (\d+)', found[-1] if found else "")
        return (int(m.group(1)), m.group(4).split("\t")[0], int(m.group(5))) if m else (None, "", 0)

    def games_cat(self):
        """settings, the Games category, into its list"""
        self.ctl("open settings", 1.0)
        for _ in range(12):
            if self.where()[1] in ("Игры", "Games"):
                break
            self.key("down")
        self.key("right", 0.6)

    def focus_title(self, title, tries=60):
        for _ in range(tries):
            if self.where()[1].startswith(title):
                return True
            self.key("down", 0.2)
        return False

    def orders(self):
        return re.findall(r"\] D settings-games: (by name|by size): (.*)", self.log())

    def stop(self):
        time.sleep(0.3)
        self.p.send_signal(signal.SIGTERM)
        try:
            self.p.wait(10)
        except subprocess.TimeoutExpired:
            self.p.kill()
        log = self.log()
        uicheck.verify(self.work, log, failures)
        return log


def titles(order):
    return [x.rsplit("=", 1)[0] for x in order.split(" | ")]


def sizes(order):
    return [x.rsplit("=", 1)[1] for x in order.split(" | ")]


# ---- the list ------------------------------------------------------------------

def list_part():
    for pf in ("pc-wide", "pc-mem"):
        for lang in ("ru", "en"):
            tag = "%s-%s" % (pf, lang)
            r = Run("zero-" + tag, {}, pf, lang)
            r.games_cat()
            log = r.stop()
            expect("0 games %s: said so, no row" % tag, "settings-games: no games" in log and
                   not r.orders(), log[-300:])
            r = Run("one-" + tag, {"g": ("Один", 300000)}, pf, lang)
            r.games_cat()
            time.sleep(1.0)
            w = r.where()
            log = r.stop()
            o = r.orders()
            expect("1 game %s: its row, its size" % tag, o and o[-1][0] == "by size" and
                   titles(o[-1][1]) == ["Один"] and sizes(o[-1][1])[0] not in ("…", "?"), o[-1:])
            expect("1 game %s: the focus on it" % tag, w[1].startswith("Один"), w)
            expect("1 game %s: the space rows" % tag, ("Карта игр" if lang == "ru" else "Games card") in log and
                   ("Память приставки" if lang == "ru" else "Device's memory") in log, "no space rows")
    # 40 games, long names, sizes one by one
    games = {}
    for i in range(40):
        name = ("Очень длинное название игры номер %d, которое не помещается в строку" % i if i % 4 == 0
                else "Game %02d" % i)
        games["g%02d" % i] = (name, 50000 * ((i * 17) % 40 + 1))
    for pf in ("pc-wide", "pc-mem"):
        for lang in ("ru", "en"):
            tag = "%s-%s" % (pf, lang)
            r = Run("forty-" + tag, games, pf, lang, {"BARE_APP_GAMES_COUNT_GAP_MS": "120"})
            r.games_cat()
            # the focus on a game while the sizes come: it stays on it
            r.focus_title("Game 05", 10)
            before = r.where()[1]
            for _ in range(60):	# until every size is known (at most 30 s)
                if r.orders() and r.orders()[-1][0] == "by size":
                    break
                time.sleep(0.5)
            after = r.where()[1]
            # down to the end and back: every row whole (uicheck)
            for _ in range(42):
                r.key("down", 0.08)
            for _ in range(42):
                r.key("up", 0.08)
            log = r.stop()
            o = r.orders()
            by_name = [x for x in o if x[0] == "by name"]
            final = o[-1] if o else ("", "")
            want = [games[k][0] for k in sorted(games, key=lambda k: (-games[k][1], games[k][0].lower()))]
            expect("40 games %s: sizes one by one" % tag, len(by_name) >= 30 and
                   sizes(by_name[0][1]).count("…") >= 35, "%d orders by name" % len(by_name))
            expect("40 games %s: by name while counting" % tag, by_name and titles(by_name[0][1]) ==
                   sorted(titles(by_name[0][1]), key=str.lower), by_name[:1])
            got = titles(final[1])
            # equal sizes (blocks) keep the names' order: compare by size only
            expect("40 games %s: then the largest first" % tag, final[0] == "by size" and len(got) == 40 and
                   [games[[k for k in games if games[k][0] == t][0]][1] for t in got] ==
                   sorted([g[1] for g in games.values()], reverse=True), got[:5])
            expect("40 games %s: the focus followed its game" % tag, before and before == after, (before, after))
            expect("40 games %s: counted once each" % tag, log.count("D settings-games: counting ") == 40,
                   log.count("D settings-games: counting "))


# ---- the cache --------------------------------------------------------------------

def cache_part():
    games = {"g%02d" % i: ("Game %02d" % i, 100000 * (i + 1)) for i in range(6)}
    r = Run("cache", games, env={"BARE_APP_GAMES_COUNT_GAP_MS": "1200"})
    r.games_cat()
    time.sleep(0.3)		# one or two counted
    r.ctl("back", 1.0)		# left while counting
    n1 = r.log().count("D settings-games: counting ")
    r.games_cat()
    time.sleep(6 * 1.3 + 2)
    log = r.log()
    counted = re.findall(r"D settings-games: counting .*/(g\d\d)$", log, re.M)
    expect("cache: left while counting: stopped", 0 < n1 < 6, n1)
    expect("cache: the next time goes on (none counted twice but the one stopped)",
           len(counted) - len(set(counted)) <= 1 and len(set(counted)) == 6, counted)
    # opened again: nothing counted
    r.ctl("back", 0.8)
    n = log.count("D settings-games: counting ")
    r.games_cat()
    time.sleep(1.5)
    log = r.log()
    expect("cache: opened again: nothing counted again", log.count("D settings-games: counting ") == n,
           log.count("D settings-games: counting ") - n)
    # a game's folder changed: that one again
    r.ctl("back", 0.8)
    time.sleep(0.05)
    with open(os.path.join(r.gdir, "g03", "new.bin"), "wb") as f:
        f.write(b"\0" * 500000)
    n = log.count("D settings-games: counting ")
    r.games_cat()
    time.sleep(2.0)
    log = r.log()
    again = re.findall(r"D settings-games: counting .*/(g\d\d)$", log, re.M)[n:]
    expect("cache: a folder changed: only it counted again", again == ["g03"], again)
    # a card write (card-rw's state changed): all again
    r.ctl("back", 0.8)
    time.sleep(0.05)
    os.utime(r.stamp, None)
    n = log.count("D settings-games: counting ")
    r.games_cat()
    time.sleep(6 * 1.3 + 1.5)
    log = r.stop()
    again = re.findall(r"D settings-games: counting .*/(g\d\d)$", log, re.M)[n:]
    expect("cache: the card written: all counted again", sorted(again) == sorted(games), again)


# ---- deleting -----------------------------------------------------------------------

def gone(r, folder):
    return not os.path.exists(os.path.join(r.gdir, folder))


def to_data(r, title):
    """the list, the focus on title, A: its data; True if there"""
    r.games_cat()
    time.sleep(0.8)
    if not r.focus_title(title):
        return False
    r.key("a", 1.0)
    return r.where()[0] == 9	# SCREEN_OPTIONS


def ask_delete_game(r):
    """on the data screen: down to "Delete the game", A: the question"""
    for _ in range(6):
        if r.where()[1] in ("Удалить игру", "Delete the game"):
            break
        r.key("down", 0.25)
    r.key("a", 0.6)
    return r.where()[2] > 0


def delete_part():
    three = {"a": ("Альфа", 200000), "b": ("Бета", 300000), "c": ("Гамма", 100000)}
    for pf, lang in (("pc-wide", "ru"), ("pc-mem", "en")):
        tag = "%s-%s" % (pf, lang)
        # B, then Cancel (focused), then Delete
        r = Run("del-" + tag, three, pf, lang)
        ok = to_data(r, "Бета")
        asked = ask_delete_game(r)
        r.key("b", 0.6)
        kept_b = not gone(r, "b") and r.where()[2] == 0
        ask_delete_game(r)
        r.key("a", 0.8)		# Cancel: focused
        kept_c = not gone(r, "b") and r.where()[2] == 0
        q = re.findall(r"D dialog: (.*)", r.log())
        ask_delete_game(r)
        r.key("down", 0.3)
        r.key("a", 0.05)	# Delete
        r.key("a", 0.05)	# ...and A again at once: dropped
        r.key("a", 2.0)
        w = r.where()
        r.ctl("back", 1.0)	# home: its games without it
        log = r.stop()
        run = json.load(open(os.path.join(r.work, "run", "games.json")))
        expect("delete %s: the data screen of Бета" % tag, ok, "not there")
        expect("delete %s: the question" % tag, asked, "none")
        expect("delete %s: its words: the game, what it frees" % tag, q and "Бета" in q[-1] and
               ("Освободится" in q[-1] or "It frees" in q[-1]), q[-1:])
        expect("delete %s: B keeps it" % tag, kept_b, "gone")
        expect("delete %s: Cancel keeps it" % tag, kept_c, "gone")
        expect("delete %s: Delete deletes it" % tag, gone(r, "b") and not gone(r, "a") and not gone(r, "c"),
               os.listdir(r.gdir))
        expect("delete %s: one delete, the A after it dropped" % tag, log.count("I files: delete: ") == 1 and
               ("dropped: deleting" in log or "dropped: a game deleted just now" in log) and
               log.count("D dialog: ") == 3, (log.count("I files: delete: "), log.count("D dialog: ")))
        expect("delete %s: back in the list, the focus on the next one" % tag,
               w[0] == 2 and w[1].startswith("Альфа"), w)	# by size: Бета, Альфа, Гамма
        orders = r.orders()
        expect("delete %s: its row gone" % tag, orders and "Бета" not in titles(orders[-1][1]), orders[-1:])
        expect("delete %s: home's games without it" % tag, "Бета" not in [g["name"] for g in run["games"]],
               [g["name"] for g in run["games"]])
    # a game running (minimised): refused, still there
    r = Run("del-running", three)
    r.ctl("launch Бета", 2.5)
    r.key("f5 wait:1200", 1.5)
    ok = to_data(r, "Бета")
    ask_delete_game(r)
    w = r.where()
    log = r.stop()
    expect("delete a running game: refused with a window", ok and "Бета runs: not deleted" in log and w[2] > 0,
           (ok, w))
    expect("delete a running game: it is there", not gone(r, "b"), "gone")
    # a folder that cannot be deleted: why, counted again
    r = Run("del-fails", three)
    locked = os.path.join(r.gdir, "b", "locked")
    os.makedirs(locked)
    open(os.path.join(locked, "x"), "w").close()
    os.chmod(locked, stat.S_IRUSR | stat.S_IXUSR)
    try:
        to_data(r, "Бета")
        ask_delete_game(r)
        r.key("down", 0.3)
        r.key("a", 2.0)
        w = r.where()
        log = r.stop()
    finally:
        os.chmod(locked, stat.S_IRWXU)
    expect("delete fails: a window says why", "not deleted wholly" in log and w[2] > 0, w)
    expect("delete fails: what is left counted again",
           log.count("I files: size: ") >= 3, log.count("I files: size: "))
    expect("delete fails: the game stays", os.path.exists(locked), "gone")
    # the folder gone by itself while the question is up
    r = Run("del-vanish", three)
    to_data(r, "Бета")
    asked = ask_delete_game(r)
    shutil.rmtree(os.path.join(r.gdir, "b"))	# a copy of the test's own
    time.sleep(2.5)
    w = r.where()
    log = r.stop()
    expect("the game gone while asked: the question goes", asked and w[2] == 0 and "its folder went" in log, w)
    expect("the game gone while asked: back in the list", w[0] == 2, w)
    expect("the game gone while asked: nothing deleted by us", "I files: delete: " not in log, "a delete")
    # deleted while the sizes are counted
    many = {"g%02d" % i: ("Game %02d" % i, 100000) for i in range(10)}
    r = Run("del-counting", many, env={"BARE_APP_GAMES_COUNT_GAP_MS": "500"})
    r.games_cat()
    time.sleep(0.6)
    r.key("a", 1.0)		# the first by name: Game 00
    ask_delete_game(r)
    r.key("down", 0.3)
    r.key("a", 2.0)
    time.sleep(10 * 0.6 + 2)
    log = r.stop()
    o = r.orders()
    expect("deleted while counting: deleted", gone(r, "g00"), os.listdir(r.gdir))
    expect("deleted while counting: the others all counted", o and o[-1][0] == "by size" and
           len(titles(o[-1][1])) == 9 and "…" not in sizes(o[-1][1]), o[-1:])


# ---- round 2's review of run 2 ---------------------------------------------------------

def snapshot(top):
    """every file under top with its bytes' digest, every directory: what
    must stay as it was"""
    import hashlib
    out = {}
    for d, dirs, files in os.walk(top):
        for n in dirs:
            out[os.path.relpath(os.path.join(d, n), top) + "/"] = None
        for n in files:
            path = os.path.join(d, n)
            out[os.path.relpath(path, top)] = hashlib.md5(open(path, "rb").read()).hexdigest()
    return out


def guard_part():
    """a game's own folder only (round 2's review of run 2, critical): a
    description <games>/<id>.ini (Пакет) has none: "—", no Delete, its
    data screen deletes nothing but its saves; the card's own directories
    (backups, recipes, install, redist, updates) are no games; a game folder
    that is a link (Ссылка) has none either; trying to delete either leaves
    every file of the card (and the link's target) byte for byte; a real
    game (Альфа) is deleted, nothing else"""
    for pf, lang in (("pc-wide", "ru"), ("pc-mem", "en")):
        tag = "guard-%s-%s" % (pf, lang)
        r = Run(tag, {"alpha": ("Альфа", 200000), "beta": ("Бета", 100000)}, pf, lang)
        r.stop_now = True
        r.p.send_signal(signal.SIGTERM)
        r.p.wait(10)
        for d in ("backups", "recipes", "install", "redist", "updates"):
            os.makedirs(os.path.join(r.gdir, d, "sub"))
            with open(os.path.join(r.gdir, d, "sub", "keep.bin"), "wb") as f:
                f.write(d.encode() * 1000)
            with open(os.path.join(r.gdir, d, "game.ini"), "w") as f:	# would be a game if scanned
                f.write("name = %s\nexe = %s\n" % (d.upper(), FAKE))
        with open(os.path.join(r.gdir, "pkg.ini"), "w") as f:
            f.write("name = Пакет\nexe = %s\n" % FAKE)
        target = os.path.join(r.work, "elsewhere")
        os.makedirs(target)
        with open(os.path.join(target, "game.ini"), "w") as f:
            f.write("name = Ссылка\nexe = %s\n" % FAKE)
        with open(os.path.join(target, "data.bin"), "wb") as f:
            f.write(b"\1" * 500000)
        os.symlink("../../elsewhere", os.path.join(r.gdir, "link"))
        os.symlink("alpha", os.path.join(r.gdir, "twin"))	# a link to a game inside: Альфа twice
        before = snapshot(r.work + "/card"), snapshot(target)
        r2 = Run.__new__(Run)
        r2.__dict__.update(r.__dict__)
        r2.p = subprocess.Popen([BARE_APP, "--platform", pf, "-v"], stdin=subprocess.PIPE,
                                stdout=open(r.log_path, "w"), stderr=subprocess.STDOUT, env=r.env)
        time.sleep(2.0)
        r = r2
        r.games_cat()
        time.sleep(3.0)
        o = r.orders()
        asked = {}
        for title in ("Пакет", "Ссылка"):
            r.ctl("back", 0.8)
            to_data(r, title)
            asked[title] = ask_delete_game(r)
            if asked[title]:		# only a mutant gets here: its Delete pressed
                r.key("down", 0.3)
                r.key("a", 3.0)
            r.key("b", 0.5)
        log = r.stop()
        after = snapshot(r.work + "/card"), snapshot(target)
        shown = titles(o[-1][1]) if o else []
        expect("guard %s: the card's own directories no games" % tag, sorted(shown) == sorted(
            ["Альфа", "Альфа", "Бета", "Пакет", "Ссылка"]), shown)
        expect("guard %s: the link inside (twin) no folder of its own" % tag, o and
               sorted(x.rsplit("=", 1)[1] for x in o[-1][1].split(" | ") if x.startswith("Альфа="))[-1] == "\u2014",
               o[-1:])
        expect("guard %s: Пакет and Ссылка have no folder of their own: —" % tag, o and
               dict(x.rsplit("=", 1) for x in o[-1][1].split(" | ")).get("Пакет") == "\u2014" and
               dict(x.rsplit("=", 1) for x in o[-1][1].split(" | ")).get("Ссылка") == "\u2014", o[-1:])
        expect("guard %s: no Delete for them" % tag, not any(asked.values()), asked)
        expect("guard %s: the card and the link's target byte for byte" % tag, before == after,
               sorted(set(before[0]) ^ set(after[0]))[:6] or "changed bytes")
        expect("guard %s: nothing deleted, nothing counted of the card" % tag, "I files: delete: " not in log and
               not re.search(r"counting .*/games$|counting .*/link$", log, re.M), re.findall(r"counting .*", log))
    # a real game deleted: only it
    r = Run("guard-real", {"alpha": ("Альфа", 200000), "beta": ("Бета", 100000)})
    for d in ("backups", "recipes"):
        os.makedirs(os.path.join(r.gdir, d))
        with open(os.path.join(r.gdir, d, "keep.bin"), "wb") as f:
            f.write(b"k" * 1000)
    before = snapshot(r.work + "/card")
    to_data(r, "Альфа")
    ask_delete_game(r)
    r.key("down", 0.3)
    r.key("a", 2.5)
    r.stop()
    after = snapshot(r.work + "/card")
    expect("guard: a game's own folder deleted, nothing else",
           {k for k in before if k.startswith("games/alpha")} == set(before) - set(after) and
           all(after[k] == before[k] for k in after), sorted(set(before) - set(after)))


def restore_part():
    """"Restore saved games" in the data mode (Settings > Games > A; round 2's
    review of run 2, critical: it said "looking for copies..." for ever): the
    copies listed under it, or "no copies"; B leaves the question"""
    for copies, pf, lang in ((1, "pc-wide", "ru"), (0, "pc-mem", "en")):
        tag = "restore-%d-%s" % (copies, lang)
        work = os.path.join(WORK, tag + "-cmd")
        shutil.rmtree(work, ignore_errors=True)
        os.makedirs(work)
        cmd = os.path.join(work, "backup.sh")
        with open(cmd, "w") as f:
            f.write("#!/bin/sh\n[ \"$1\" = copies ] || exit 1\n" + (
                "printf 'card\\t%s/a.zip\\t4096\\t2026-11-28 10:00\\tauto\\n'\n" % work if copies else "") + "exit 0\n")
        os.chmod(cmd, 0o755)
        r = Run(tag, {"alpha": ("Альфа", 1000)}, pf, lang, env={"BARE_APP_BACKUP": cmd})
        to_data(r, "Альфа")
        for _ in range(12):
            if r.where()[1] in ("Восстановить сохранения", "Restore saved games"):
                break
            r.key("down", 0.25)
        on = r.where()[1]
        r.key("a", 2.5)
        w = r.where()
        if copies:
            r.key("a", 0.8)		# the copy: its question
            q = r.where()
            r.key("b", 0.6)		# not restored
        log = r.stop()
        expect("restore %s: on the row in the data mode" % tag, on in ("Восстановить сохранения", "Restore saved games"),
               on)
        if copies:
            expect("restore %s: the copy listed, the focus on it" % tag, w[1].startswith("2026-11-28") and
                   "alpha: 1 copies shown (the data mode)" in log, w)
            expect("restore %s: its question, B leaves it, nothing restored" % tag, q[2] > 0 and
                   " restore " not in log, q)
        else:
            expect("restore %s: no copies said" % tag, "alpha: 0 copies shown (the data mode)" in log,
                   re.findall(r"options: .*copies.*", log))


def partial_part():
    """a delete that fails half way (round 2's review of run 2): the game's
    description (game.ini) goes last, so the game stays in the list and may
    be deleted again; the window names the file inside the folder"""
    r = Run("partial", {"a": ("Альфа", 200000), "b": ("Бета", 300000)})
    locked = os.path.join(r.gdir, "b", "zz", "locked")
    os.makedirs(locked)
    open(os.path.join(locked, "x"), "w").close()
    os.chmod(locked, stat.S_IRUSR | stat.S_IXUSR)
    try:
        to_data(r, "Бета")
        ask_delete_game(r)
        r.key("down", 0.3)
        r.key("a", 2.5)
        log = r.log()
        r.key("b", 0.5)		# the window
        r.ctl("back", 0.8)
        r.games_cat()
        time.sleep(2.0)
        o = r.orders()
        r.stop()
    finally:
        os.chmod(locked, stat.S_IRWXU)
    q = re.findall(r"D dialog: (.*)", log)
    expect("partial: game.ini still there", os.path.exists(os.path.join(r.gdir, "b", "game.ini")),
           os.listdir(os.path.join(r.gdir, "b")))
    expect("partial: the game still listed (deleted again from there)", o and "Бета" in titles(o[-1][1]), o[-1:])
    expect("partial: the window names the file inside the folder", q and "zz/locked/x" in q[-1], q[-1:])


def stale_part():
    """another writer changed a game while bare_app deleted another (round 2's
    review of run 2: "Первая = 112 КБ" of 3.1 MB): counted again, not the
    old size kept"""
    r = Run("stale", {"a": ("Первая", 100000), "b": ("Вторая", 200000), "c": ("Третья", 300000)})
    os.makedirs(os.path.join(r.gdir, "a", "sub"))
    r.games_cat()
    time.sleep(3.0)
    r.ctl("back", 0.8)
    to_data(r, "Третья")
    with open(os.path.join(r.gdir, "a", "sub", "big.bin"), "wb") as f:	# inside: a's own time stays
        f.write(b"\1" * 3000000)
    os.utime(r.stamp, None)		# that writer's stamp
    ask_delete_game(r)
    r.key("down", 0.3)
    r.key("a", 3.0)
    time.sleep(3.0)
    o = r.orders()
    r.stop()
    sz = dict(x.rsplit("=", 1) for x in o[-1][1].split(" | ")) if o else {}
    expect("stale: the game another writer changed counted again", sz.get("Первая", "").startswith(("3,", "2,9")),
           o[-1:])


def deleting_power_part():
    """the power menu while a game is deleted (the coordinator's answer to
    round 2's review of run 2): turn off refused, said"""
    r = Run("del-power", {"a": ("Альфа", 1000)}, env={"BARE_APP_SUSPEND": "/bin/true"})
    big = os.path.join(r.gdir, "a", "many")
    for s in range(60):
        os.makedirs(os.path.join(big, "s%02d" % s))
        for k in range(500):
            open(os.path.join(big, "s%02d" % s, "f%d" % k), "w").close()
    to_data(r, "Альфа")
    ask_delete_game(r)
    r.key("down", 0.3)
    r.key("a", 0.2)
    r.key("power:1800 wait:300", 2.3)		# the menu, held
    r.key("up wait:150 a", 1.0)			# the last choice: turn off
    log = r.log()
    time.sleep(3)
    r.stop()
    if "menu: turn off" not in log:
        expect("deleting, the power menu: nothing chosen (its keys dropped)", "power off" not in log and
               "going to sleep" not in log, re.findall(r"power: .*", log))
    else:
        expect("deleting, the power menu: turn off refused, said", "refused: a game is deleted" in log and
               "power off" not in log.split("refused: a game is deleted")[-1][:200], re.findall(r"power: .*", log))


def many_part():
    """more games than the list holds (round 2's review of run 2): said in the
    log, a line at the list's end; the 65th game.ini: said"""
    games = {"g%02d" % i: ("Game %02d" % i, 10) for i in range(66)}
    r = Run("many", games, "pc-wide", "en")
    r.games_cat()
    time.sleep(2.0)
    log = r.stop()
    expect("many: the games left out said", "more than 64 games" in log, re.findall(r"W .*more than.*", log))


def to_saves_delete(r, title):
    """the game's options by the FIFO, the focus on "Delete saved games and
    settings"; True if there"""
    r.ctl("options %s" % title, 1.5)
    for _ in range(14):
        if r.where()[1] in ("Удалить сохранения и настройки", "Delete saved games and settings"):
            return True
        r.key("down", 0.25)
    return False


def saves_part():
    """a game's own saves only (the second review of round 2's run 2,
    critical: a game.ini in a folder "wine" deleted the Wine prefix, every
    Windows game's saves): a game whose saves would be a directory of the
    system's data or another game's (wine, doom, logs; the built-in Doom's)
    has no delete of them (the row grey, said); its saves a link: none; the
    saves made a link between the question and Delete: refused in the job's
    thread; a game of its own: exactly its saves go"""
    def build(r):
        saves = os.path.join(r.data, "saves")
        pre = os.path.join(saves, "wine", "prefix", "drive_c", "users", "me", "Documents", "OtherGame")
        os.makedirs(pre)
        with open(os.path.join(pre, "save.sav"), "w") as f:
            f.write("precious" * 100)
        os.makedirs(os.path.join(saves, "wine", "games", "nfsmw"))
        open(os.path.join(saves, "wine", "games", "nfsmw", "x"), "w").write("y")
        for d in ("doom", "logs", "norm", "other", "sw"):
            os.makedirs(os.path.join(saves, d))
            with open(os.path.join(saves, d, "s.sav"), "w") as f:
                f.write(d * 50)
        os.makedirs(os.path.join(r.work, "elsewhere"))
        with open(os.path.join(r.work, "elsewhere", "keep.sav"), "w") as f:
            f.write("keep" * 50)
        os.symlink("../../elsewhere", os.path.join(saves, "lnk"))
    games = {"wine": ("Игра wine", 1000), "doom": ("Игра doom", 1000), "logs": ("Игра logs", 1000),
             "lnk": ("Игра lnk", 1000), "norm": ("Игра norm", 1000), "sw": ("Игра sw", 1000)}
    r = Run("saves", games)
    r.p.send_signal(signal.SIGTERM)
    r.p.wait(10)
    build(r)
    r.p = subprocess.Popen([BARE_APP, "--platform", "pc-wide", "-v"], stdin=subprocess.PIPE,
                           stdout=open(r.log_path, "w"), stderr=subprocess.STDOUT, env=r.env)
    time.sleep(2.0)
    before = snapshot(r.data), snapshot(os.path.join(r.work, "elsewhere"))
    locked = {}
    for name in ("Игра wine", "Игра doom", "Игра logs", "Игра lnk"):
        there = to_saves_delete(r, name)
        n = len(re.findall(r"D dialog: ", r.log()))
        r.key("a", 0.8)			# on the grey row: nothing
        asked = len(re.findall(r"D dialog: ", r.log())) > n
        if asked:			# a mutant: its Delete pressed
            r.key("down", 0.3)
            r.key("a", 2.0)
        locked[name] = there and not asked
        r.ctl("back", 0.6)
    # the saves made a link between the question and Delete
    to_saves_delete(r, "Игра sw")
    r.key("a", 0.8)
    asked_sw = r.where()[2] > 0
    sw = os.path.join(r.data, "saves", "sw")
    shutil.rmtree(sw)		# the test's own copy
    os.symlink("../../elsewhere", sw)
    r.key("down", 0.3)
    r.key("a", 2.0)
    w_sw = r.where()
    r.key("b", 0.5)
    r.ctl("back", 0.6)
    link_kept = os.path.islink(sw)
    if os.path.lexists(sw):
        os.unlink(sw)
    os.makedirs(sw)
    with open(os.path.join(sw, "s.sav"), "w") as f:
        f.write("sw" * 50)
    # a game of its own: its saves go, nothing else
    to_saves_delete(r, "Игра norm")
    r.key("a", 0.8)
    r.key("down", 0.3)
    r.key("a", 2.0)
    log = r.stop()
    after = snapshot(r.data), snapshot(os.path.join(r.work, "elsewhere"))
    expect("saves: wine, doom, logs, a link: no delete of them", all(locked.values()), locked)
    expect("saves: said in the log", log.count("its saves are not its own: no delete") >= 4 and
           "not this game's own saves" in log, re.findall(r"W games: .*own saves.*", log)[:3])
    expect("saves: made a link after the question: refused in the job's thread, said, the link kept", asked_sw and
           "is not the game's own saves" in log and w_sw[2] > 0 and link_kept, (asked_sw, w_sw, link_kept))
    gone = sorted(set(before[0]) - set(after[0]))
    expect("saves: a game of its own: exactly its saves gone", gone == ["saves/norm/", "saves/norm/s.sav"], gone)
    expect("saves: every other byte as it was (the Wine prefix, the others, the link's target)",
           all(after[0].get(k) == v for k, v in before[0].items() if not k.startswith("saves/norm")) and
           before[1] == after[1], [k for k, v in before[0].items() if after[0].get(k) != v][:6])
    # the built-in Doom and a card's game.ini of the same saves (HOME's
    # Doom directory as the native games' data root): the card's has none,
    # the built-in one keeps its own
    r = Run("saves-doom", {"doom": ("Игра doom", 1000)})
    r.p.send_signal(signal.SIGTERM)
    r.p.wait(10)
    root = os.path.join(r.work, "home", ".local", "share", "bare_app")
    os.makedirs(os.path.join(root, "doom"))
    with open(os.path.join(root, "doom", "doom.cfg"), "w") as f:
        f.write("cfg" * 30)
    r.env["BARE_APP_NATIVE_DATA"] = root
    r.p = subprocess.Popen([BARE_APP, "--platform", "pc-wide", "-v"], stdin=subprocess.PIPE,
                           stdout=open(r.log_path, "w"), stderr=subprocess.STDOUT, env=r.env)
    time.sleep(2.0)
    card = to_saves_delete(r, "Игра doom")
    n = len(re.findall(r"D dialog: ", r.log()))
    r.key("a", 0.8)
    card_asked = len(re.findall(r"D dialog: ", r.log())) > n
    if card_asked:
        r.key("b", 0.5)
    r.ctl("back", 0.6)
    builtin = to_saves_delete(r, "doom")
    r.key("a", 0.8)
    builtin_asked = r.where()[2] > 0
    r.key("b", 0.5)		# Cancel: nothing deleted
    log = r.stop()
    expect("saves: a card's game.ini of the built-in Doom's saves: no delete", card and not card_asked,
           (card, card_asked))
    expect("saves: the built-in Doom keeps the delete of its own", builtin and builtin_asked, (builtin, builtin_asked))
    expect("saves: the built-in Doom's saves there", os.path.exists(os.path.join(root, "doom", "doom.cfg")), "gone")


# ---- the card with the computer ------------------------------------------------------

def usb_part():
    usb = os.path.join(WORK, "usb-fake")
    shutil.rmtree(usb, ignore_errors=True)
    os.makedirs(usb)
    r = Run("usb", {"a": ("Альфа", 1000)}, env={
        "BARE_APP_USB_DISK": os.path.join(HERE, "fake_usb_disk.sh"), "FAKE_USB_DIR": usb, "FAKE_USB_START_S": "1"})
    r.ctl("open usb-disk", 3.0)
    r.games_cat()
    time.sleep(1.0)
    log = r.stop()
    expect("the card with the computer: no games, said", "the games card is with the computer: no games" in log,
           log[-400:])


for part in PARTS:
    {"list": list_part, "cache": cache_part, "delete": delete_part, "usb": usb_part, "guard": guard_part,
     "restore": restore_part, "partial": partial_part, "stale": stale_part, "power": deleting_power_part,
     "many": many_part, "saves": saves_part}[part]()

if failures:
    print("\n%d failed:\n  %s" % (len(failures), "\n  ".join(failures)))
    sys.exit(1)
if not os.environ.get("UI_GAMES_KEEP"):
    shutil.rmtree(WORK, ignore_errors=True)
print("all ok")
