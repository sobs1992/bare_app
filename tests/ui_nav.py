#!/usr/bin/env python3
"""
Invariant 3 of the screens (docs/ARCHITECTURE.md, "Сетка экранов"): in the
menus the D-pad, the left stick and the right stick are the same arrows,
with the same auto-repeat; the screens that take a stick for themselves
(the input test, the media viewer, a running game) get no arrows from it.

Runs bare_app (-p pc-mem, the LVGL backend, -v) with a scripted gamepad
(drivers/input_script.c: "down", "ly=1") and its FIFO, and compares the
focus it logs after each key ("focus: 3/7 Wi-Fi", port_input.c):

  1. the same moves from each source on home, in the library, in the
     settings, in the quick menu and in the quick menu over a game: the
     same focus, one after the other, and more than a few moves;
  2. a direction held 1.1 s: as many moves from a stick as from the D-pad
     (the delay and the period of core/input's repeat);
  3. the input test: the sticks make no arrows (no "view: up down"),
     the game: its right stick none, its left one its own D-pad (the
     game gets GP_DOWN, fake_game says "button 1"), its axes all;
  4. the right stick held in a game when the quick menu comes makes no
     move until it has been let go (a menu is not moved by the camera);
  5. by what goes on, not by the screen: the game's screen telling why the
     game did not start is a menu (both sticks scroll its text); the lock
     screen takes no stick (three pushes do not unlock it, three presses
     of A do).

usage: ui_nav.py BARE_APP FAKE_GAME WORKDIR [platform...]
Everything in WORKDIR (HOME, the config, the games: 12 game.ini of FAKE_GAME).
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
PLATFORMS = sys.argv[4:] or ["pc-mem"]
GAMES = 12

FOCUS = re.compile(r"\] D focus: (.*)")
ARROW = re.compile(r"\] D view: (up|down|left|right) down")
failures = []


def setup():
    shutil.rmtree(WORK, ignore_errors=True)
    os.makedirs(os.path.join(WORK, "home"))
    games = os.path.join(WORK, "games")
    for i in range(GAMES):
        d = os.path.join(games, "g%02d" % i)
        os.makedirs(d)
        with open(os.path.join(d, "game.ini"), "w") as f:
            f.write("name = Game %02d\nexe = %s\n" % (i, FAKE))
    # a game that cannot start: its screen says why
    os.makedirs(os.path.join(games, "zbad"))
    with open(os.path.join(games, "zbad", "game.ini"), "w") as f:
        f.write("name = Bad Game\nexe = /nonexistent/x\n")


def run(platform, steps):
    """steps: script words (str) or ("ctl", "open settings") or ("sleep", s);
    returns the log"""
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
        "BARE_APP_LANG": "en",
    })
    env.update(uicheck.ENV)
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
                # the script takes its own time: wait for it word by word
                time.sleep(script_ms(st) / 1000 + 0.05)
        time.sleep(0.3)
        p.send_signal(signal.SIGTERM)
        try:
            p.wait(10)
        except subprocess.TimeoutExpired:
            p.kill()
            failures.append("%s: bare_app did not end" % platform)
    with open(logpath, errors="replace") as f:
        log = f.read()
    uicheck.verify("%s %s" % (platform, " ".join(s if isinstance(s, str) else s[1] if isinstance(s[1], str) else "" for s in steps)[:50]), log, failures)
    return log


def script_ms(words):
    """how long the script takes over these words (input_script.c: 150 ms
    between words, a press held 30 ms or its :ms)"""
    ms = 0
    for w in words.split():
        if w.startswith("wait:"):
            ms += int(w[5:])
        elif "=" in w:
            ms += 150
        else:
            ms += (int(w.split(":")[1]) if ":" in w else 30) + 150
    return ms


AXIS = {"down": ("y", 1), "up": ("y", -1), "right": ("x", 1), "left": ("x", -1)}


def moves(source, dirs, hold=250):
    out = []
    for d in dirs:
        if source == "dpad":
            out.append("%s:%d wait:250" % (d, hold))
        else:
            a, v = AXIS[d]
            st = "l" if source == "left" else "r"
            out.append("%s%s=%d wait:%d %s%s=0 wait:250" % (st, a, v, hold - 150, st, a))
    return " ".join(out)


def focus(log):
    return [m.group(1) for m in FOCUS.finditer(log)]


def same(what, platform, prefix, dirs, minimum, hold=250):
    got = {}
    for src in ("dpad", "left", "right"):
        log = run(platform, prefix + [moves(src, dirs, hold)])
        got[src] = focus(log)
    print("%s %s: %s" % (platform, what, got["dpad"]))
    if len(got["dpad"]) < minimum:
        failures.append("%s %s: the D-pad moved the focus %d times, wanted %d or more: %s" %
                        (platform, what, len(got["dpad"]), minimum, got["dpad"]))
    for src in ("left", "right"):
        if got[src] != got["dpad"]:
            failures.append("%s %s: the %s stick took the focus elsewhere:\n  D-pad %s\n  %s %s" %
                            (platform, what, src, got["dpad"], src, got[src]))


def after(log, marker):
    i = log.find(marker)
    return log[i:] if i >= 0 else ""


setup()
SEQ = ["down", "down", "right", "down", "up", "left", "down", "down", "up"]
HOME = ["right", "right", "down", "right", "left", "up", "right", "left", "left"]
for pf in PLATFORMS:
    to_library = ["right:30 wait:100 " * 10 + "a wait:800"]
    same("home", pf, [], HOME, 6)
    same("library", pf, to_library, ["right", "down", "right", "down", "left", "up", "down", "right"], 6)
    same("settings", pf, [("ctl", "open settings")], SEQ, 6)
    # over the settings: home builds itself again when its games' folders change
    same("quick menu", pf, [("ctl", "open settings"), "f6:100 wait:500"], SEQ, 5)
    same("quick menu over a game", pf, [("ctl", "launch Game 03"), ("sleep", 1.0), "f6:100 wait:500"], SEQ, 5)
    # held: the repeat
    same("settings, held 1.1 s", pf, [("ctl", "open settings")], ["down"], 4, hold=1100)

    # the input test: no arrows from the sticks (its own D-pad: D-pad sticks none)
    log = run(pf, [("ctl", "open input"), moves("left", SEQ) + " " + moves("right", SEQ)])
    tail = after(log, "D-pad sticks: none")
    if not tail:
        failures.append("%s input test: the sticks stayed the D-pad's" % pf)
    elif ARROW.search(tail) or FOCUS.search(tail):
        failures.append("%s input test: a stick made an arrow: %s" %
                        (pf, (ARROW.search(tail) or FOCUS.search(tail)).group(0)))

    # a game: the right stick's no arrows, the left one's the game's own
    log = run(pf, [("ctl", "launch Game 03"), ("sleep", 1.0), moves("right", ["down", "right"])])
    tail = after(log, "D-pad sticks: left")
    if not tail or ARROW.search(tail) or "fake: axis 3 32767" not in tail:
        failures.append("%s game, right stick: %s" % (pf, "no arrows wanted, its axis to the game"))
    log = run(pf, [("ctl", "launch Game 03"), ("sleep", 1.0), moves("left", ["down"])])
    if "fake: button 1 down" not in after(log, "D-pad sticks: left"):
        failures.append("%s game, left stick: its down did not reach the game" % pf)

    # the right stick held in a game, then the quick menu: no move till let go
    log = run(pf, [("ctl", "launch Game 03"), ("sleep", 1.0), "ry=1 wait:300 f6:100 wait:900",
                   "ry=0 wait:300 ry=1 wait:100 ry=0 wait:300"])
    tail = after(after(log, "D-pad sticks: left\n"), "D-pad sticks: left, right")
    f = focus(tail)
    if not tail or len(f) != 1:
        failures.append("%s quick menu over a game, right stick held: %d moves, wanted 1 "
                        "(after letting go): %s" % (pf, len(f), f))

    # 5. a game that did not start: its screen is a menu, the right stick scrolls it
    log = run(pf, [("ctl", "launch Bad Game"), ("sleep", 1.5), "ry=1 wait:400 ry=0 wait:300"])
    tail = after(log, "launch Bad Game")
    if "screen 4" not in tail or "D-pad sticks: left\n" in tail:
        failures.append("%s the game's error screen: not shown, or a game took the sticks" % pf)
    elif not ARROW.search(tail):
        failures.append("%s the game's error screen: the right stick made no arrow" % pf)
    # the lock screen: three pushes of a stick do not unlock, three presses of A do
    log = run(pf, ["power wait:600 power wait:800",
                   "ly=1 wait:200 ly=0 wait:200 ly=1 wait:200 ly=0 wait:200 ly=1 wait:200 ly=0 wait:400"])
    if "] I view: locked" not in log:
        failures.append("%s the lock screen did not come (power, power)" % pf)
    elif "unlocked" in log:
        failures.append("%s the lock screen: three pushes of a stick unlocked it" % pf)
    log = run(pf, ["power wait:600 power wait:800", "a wait:200 a wait:200 a wait:600"])
    if "unlocked" not in log:
        failures.append("%s the lock screen: three presses of A did not unlock it" % pf)

shutil.rmtree(WORK, ignore_errors=True)
if failures:
    print("\n".join("FAIL " + f for f in failures))
    sys.exit(1)
print("ok")
