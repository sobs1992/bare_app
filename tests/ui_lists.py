#!/usr/bin/env python3
"""
Invariants 1 and 2 of the screens (docs/ARCHITECTURE.md, "Сетка экранов"):
every row of a list is seen whole or not at all, the focus never on a row
cut, a thin bar while some rows are out of the window, none otherwise.

Runs bare_app (LVGL, -p pc-mem 480x320 and pc-wide 854x480, Russian: the
longest texts) with BARE_APP_UI_CHECK=1: after every key widgets/list.c
measures every list on the screen (ui_list_check(): a row drawn that
crosses its window's edge, the bar missing or shown for nothing, a
scrolling container that is not a list) and logs "ui-check: ...". Each
list screen is opened and its list scrolled to the end and back with the
D-pad; the test wants no problem logged, the screen measured, and the bar
seen where the list is longer than its window.

usage: ui_lists.py BARE_APP FAKE_GAME WORKDIR [platform...]
(UI_LISTS_ONLY=text: only the scenes whose name has it; UI_LISTS_KEEP=1: WORKDIR
and the last log kept)
Everything in WORKDIR (HOME with files for the file manager, the config,
the games: game.ini of FAKE_GAME).
"""
import os
import re
import shutil
import signal
import subprocess
import sys
import time

BARE_APP, FAKE, WORK = sys.argv[1:4]
PLATFORMS = sys.argv[4:] or ["pc-mem", "pc-wide"]
SCREEN = {"home": 0, "input": 1, "settings": 2, "game": 4, "wifi": 5, "controls": 8, "options": 9,
          "motion": 10, "files": 12, "tasks": 13, "battery": 15, "bluetooth": 16, "update": 17,
          "install": 18, "memcal": 19, "web": 20}
CHECK = re.compile(r"\] I ui-check: screen (-?\d+): (\d+) lists, (\d+) rows, (\d+) bars, (\d+) problems")
PROBLEM = re.compile(r"\] W ui-check: (.*)")
failures = []


def setup():
    shutil.rmtree(WORK, ignore_errors=True)
    home = os.path.join(WORK, "home")
    os.makedirs(home)
    for i in range(30):
        with open(os.path.join(home, "file%02d.txt" % i), "w") as f:
            f.write("x\n")
    for i in range(3):
        d = os.path.join(WORK, "games", "g%02d" % i)
        os.makedirs(d)
        with open(os.path.join(d, "game.ini"), "w") as f:
            f.write("name = Game %02d\nexe = %s\n" % (i, FAKE))


def keys(word, n):
    return " ".join("%s wait:120" % word for _ in range(n))


def run(platform, steps):
    conf = os.path.join(WORK, "bare_app.conf")
    if os.path.exists(conf):
        os.unlink(conf)
    env = dict(os.environ)
    env.update({
        "HOME": os.path.join(WORK, "home"),
        "BARE_APP_CONFIG": conf,
        "BARE_APP_CTL": os.path.join(WORK, "ctl"),
        "BARE_APP_NATIVE_DIRS": os.path.join(WORK, "games"),
        "BARE_APP_NATIVE_DATA": os.path.join(WORK, "data"),
        "BARE_APP_WINE_GAMES": os.path.join(WORK, "none"),
        "BARE_APP_LANG": "ru",
        "BARE_APP_UI_CHECK": "1",
    })
    env.pop("BARE_APP_SHOT", None)
    logpath = os.path.join(WORK, "log")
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
                time.sleep(0.8)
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
    with open(logpath) as f:
        return f.read()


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


def scene(platform, name, screen, steps, bar):
    """bar: the list is longer than its window here (the bar must show)"""
    if os.environ.get("UI_LISTS_ONLY") and os.environ["UI_LISTS_ONLY"] not in name:
        return
    log = run(platform, steps)
    checks = [m for m in CHECK.finditer(log) if int(m.group(1)) == SCREEN[screen]]
    problems = PROBLEM.findall(log)
    bars = max((int(m.group(4)) for m in checks), default=0)
    rows = max((int(m.group(3)) for m in checks), default=0)
    print("%s %-28s %3d checks, up to %3d rows, bar %s, %d problems" %
          (platform, name, len(checks), rows, "seen" if bars else "never", len(problems)))
    for p in sorted(set(problems)):
        failures.append("%s %s: %s" % (platform, name, p))
    if not checks or not any(int(m.group(2)) for m in checks):
        failures.append("%s %s: no list measured on screen %d" % (platform, name, SCREEN[screen]))
    if bar and not bars:
        failures.append("%s %s: the list is longer than its window, no bar seen" % (platform, name))


setup()
for pf in PLATFORMS:
    big = pf != "pc-mem"
    cats = []
    for i in range(8):
        cats += ["right wait:200", keys("down", 14), keys("up", 14), "left wait:200", "down wait:200"]
    scene(pf, "settings", "settings", [("ctl", "open settings")] + cats, True)
    scene(pf, "quick menu", "settings", [("ctl", "open settings"), "f6:100 wait:400", keys("down", 10),
                                         keys("up", 10)], not big)
    scene(pf, "quick menu over a game", "game", [("ctl", "launch Game 01"), ("sleep", 1.0), "f6:100 wait:400",
                                                 keys("down", 10)], not big)
    scene(pf, "wifi", "wifi", [("ctl", "open wifi"), ("sleep", 1.0), keys("down", 12), keys("up", 12)], True)
    scene(pf, "bluetooth", "bluetooth", [("ctl", "open bluetooth"), ("sleep", 3.0), keys("down", 14),
                                         keys("up", 14)], True)
    scene(pf, "files, the panel", "files", [("ctl", "open files"), keys("down", 34), keys("up", 34)], True)
    scene(pf, "files, the menu", "files", [("ctl", "open files"), "down wait:200 x wait:400",
                                           keys("down", 14), keys("up", 14), "b wait:300"], not big)
    scene(pf, "tasks", "tasks", [("ctl", "open tasks"), ("sleep", 1.5), keys("down", 40), "x wait:600",
                                 keys("down", 20), keys("up", 20)], True)
    scene(pf, "options", "options", [("ctl", "options Game 01"), ("sleep", 0.5), keys("down", 10),
                                     keys("up", 10)], False)
    # X on the first tile: home is built again with the games 2 s after the start
    scene(pf, "controls", "controls", ["wait:2500 x wait:800", keys("down", 45), keys("up", 6)], True)
    # the sticks there (the script declares a stick it moves): their tune
    scene(pf, "input test, its tune", "input", ["lx=0 ly=0 rx=0 ry=0", ("ctl", "open input"),
                                                 "x wait:100 x wait:400",
                                                 keys("down", 12), keys("up", 12)], not big)
    scene(pf, "memory calibration", "memcal", [("ctl", "open memcal"), keys("down", 6), keys("up", 6)], False)
    scene(pf, "update", "update", [("ctl", "open update"), keys("down", 6), keys("up", 6)], False)
    scene(pf, "install", "install", [("ctl", "open install"), keys("down", 6)], False)
    scene(pf, "the device in a browser", "web", [("ctl", "open web"), keys("down", 6), keys("up", 6)], False)
    scene(pf, "battery, usage", "battery", [("ctl", "open battery"), "r1 wait:200 r1 wait:200",
                                            keys("down", 10), keys("up", 10)], False)
    scene(pf, "motion sensor", "motion", [("ctl", "open settings"), keys("down", 4), "right wait:200",
                                          keys("down", 2), "a wait:600", keys("down", 4), keys("up", 4)], False)

if not os.environ.get("UI_LISTS_KEEP"):
    shutil.rmtree(WORK, ignore_errors=True)
if failures:
    print("\n".join("FAIL " + f for f in failures))
    sys.exit(1)
print("ok")
