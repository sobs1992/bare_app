#!/usr/bin/env python3
"""
Invariants 1 and 2 of the screens (docs/ARCHITECTURE.md, "Сетка экранов"):
every row of a list is seen whole or not at all, the focus never on a row
cut, a thin bar while some rows are out of the window, none otherwise.

Runs bare_app (LVGL, -p pc-mem 480x320 and pc-wide 854x480, in Russian
and in English) with BARE_APP_UI_CHECK=1: after every key widgets/list.c
measures every list on the screen in its window of rows (ui_list_check():
a row drawn that crosses the window's edge, a row inside it not drawn, room
for the next row left empty under the last one, a row the list never shows
however its focus moves, the bar missing or shown for nothing, a scrolling
container that is not a list) and widgets/console.c the hint line (a hint
longer than its line), and logs "ui-check: ...". Each list screen is opened
and its list scrolled to the end and back with the D-pad; the test wants no
problem logged, the screen measured, and the bar seen where the list is
longer than its window.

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

import uicheck

BARE_APP, FAKE, WORK = sys.argv[1:4]
PLATFORMS = sys.argv[4:] or ["pc-mem", "pc-wide"]
LANGS = (os.environ.get("UI_LISTS_LANGS") or "ru en").split()
SCREEN = {"home": 0, "input": 1, "settings": 2, "game": 4, "wifi": 5, "controls": 8, "options": 9,
          "motion": 10, "library": 11, "files": 12, "tasks": 13, "battery": 15, "bluetooth": 16, "update": 17,
          "install": 18, "memcal": 19, "web": 20}
CHECK = re.compile(r"\] I ui-check: screen (-?\d+): (\d+) lists, (\d+) rows, (\d+) bars, (\d+) problems")
PROBLEM = re.compile(r"\] W ui-check: (.*)")
STEP = re.compile(r"\] D ui-check: screen -?\d+: (?:list .*: a step (?:down|up)(?: to .*)?, the window moved (-?\d+) px|"
                  r"rows of the screen's own: a step (?:down|up), moved (-?\d+) rows)")
failures = []
totals = [0, 0, 0]	# steps, moves, problems


def setup():
    shutil.rmtree(WORK, ignore_errors=True)
    home = os.path.join(WORK, "home")
    os.makedirs(home)
    for i in range(30):
        with open(os.path.join(home, "file%02d.txt" % i), "w") as f:
            f.write("x\n")
    # a name longer than a panel's row (cut with dots there)
    with open(os.path.join(home, "a file with a name far too long for one row of a panel.txt"), "w") as f:
        f.write("x\n")
    # a battery and a backlight for the simulator: every row the GO Ultra's
    # quick menu has (round 2's R9: the tall brightness and volume rows)
    for d, attrs in (("battery", {"present": "1", "capacity": "77", "status": "Discharging"}),
                     ("backlight", {"brightness": "100", "max_brightness": "255", "bl_power": "0"})):
        os.makedirs(os.path.join(WORK, "sys", d))
        for k, v in attrs.items():
            with open(os.path.join(WORK, "sys", d, k), "w") as f:
                f.write(v + "\n")
    # the device in a browser with its server (ctl_web's test places), a PIN
    web = os.path.join(WORK, "web")
    os.makedirs(os.path.join(web, "udc", "x"))
    os.makedirs(os.path.join(web, "card"))
    with open(os.path.join(web, "udc", "x", "state"), "w") as f:
        f.write("not attached\n")
    with open(os.path.join(web, "S43web"), "w") as f:
        f.write("#!/bin/sh\nexit 0\n")
    os.chmod(os.path.join(web, "S43web"), 0o755)
    os.makedirs(os.path.join(home, "sub"))
    with open(os.path.join(home, "sub", "pic.png"), "wb") as f:
        f.write(b"\x89PNG")
    for i in range(3):
        d = os.path.join(WORK, "games", "g%02d" % i)
        os.makedirs(d)
        with open(os.path.join(d, "game.ini"), "w") as f:
            # the third a title too long for a header, a tile, a dialog
            f.write("name = %s\nexe = %s\n" % ("Game %02d" % i if i < 2 else
                                                "Game 02: The Very Long Title of a Game, Its Subtitle", FAKE))


def games40():
    """40 games, every fourth with a name longer than a row, each a file"""
    for i in range(40):
        d = os.path.join(WORK, "games40", "g%02d" % i)
        os.makedirs(d)
        with open(os.path.join(d, "game.ini"), "w") as f:
            f.write("name = %s\nexe = %s\n" % ("Очень длинное название игры номер %d, которое не помещается в "
                                               "строку" % i if i % 4 == 0 else "Game %02d" % i, FAKE))
        with open(os.path.join(d, "data.bin"), "wb") as f:
            f.write(b"\0" * (4096 * (i + 1)))


def update_env():
    """the update screen's made-up A/B (as tests/ui_rows.py's): slot a runs
    1.0 (build 5), b holds 0.9 (build 4, the spare), five update files: two
    newer, one older (its caption), one without a number (its caption)"""
    import io
    import tarfile
    d = os.path.join(WORK, "update-bin")
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(os.path.join(d, "upd"))
    ab, su, rel = (os.path.join(d, n) for n in ("ab-state", "system-update", "sdk-release"))
    with open(ab, "w") as f:
        f.write('#!/bin/sh\ncase "$1" in release) [ "$2" = a ] && printf "SDK=1.0\\nBUILD=5\\n" || '
                'printf "SDK=0.9\\nBUILD=4\\n";; *) echo running=a;; esac\n')
    with open(su, "w") as f:
        f.write('#!/bin/sh\nexit 0\n')
    for x in (ab, su):
        os.chmod(x, 0o755)
    with open(rel, "w") as f:
        f.write("FIRMWARE=test\n")
    for version, build in (("2.0", None), ("3.0", "3"), ("4.0", "7"), ("4.1", "6-dirty"), ("1.0", "5")):
        ini = ("FIRMWARE=test\nVERSION=%s\n%s" % (version, "BUILD=%s\n" % build if build else "")).encode()
        with tarfile.open(os.path.join(d, "upd", "u-%s.upd" % version), "w", format=tarfile.USTAR_FORMAT) as t:
            info = tarfile.TarInfo("update.ini")
            info.size = len(ini)
            t.addfile(info, io.BytesIO(ini))
    return {"BARE_APP_AB_STATE": ab, "BARE_APP_SYSTEM_UPDATE": su, "BARE_APP_SDK_RELEASE": rel,
            "BARE_APP_UPDATE_DIRS": os.path.join(d, "upd")}


def keys(word, n):
    return " ".join("%s wait:120" % word for _ in range(n))


def run(platform, lang, steps, env_extra=None):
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
        "BARE_APP_LANG": lang,
    })
    env.update(uicheck.ENV)
    env.update(env_extra or {})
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
    with open(logpath, errors="replace") as f:	# a name cut in a character: still read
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


def scene(platform, name, screen, steps, bar, env=None, cats_all=False, ends=False):
    """bar: the list is longer than its window here (the bar must show);
    env: more variables (the simulator's networks and devices); cats_all:
    every category of the settings was opened (the scene cannot shrink);
    ends: the list has rows past its last row to focus (round 4: a press
    past it scrolls them, the check measured it)"""
    if os.environ.get("UI_LISTS_ONLY") and os.environ["UI_LISTS_ONLY"] not in name:
        return
    for lang in LANGS:
        one(platform, lang, name, screen, steps, bar, env, cats_all, ends)


def rank(button):
    """B12: the hints' order, Y X (others) (arrows) B A"""
    if button == "Y":
        return 0
    if button == "X":
        return 1
    if button[:1] == "B" and (len(button) == 1 or ord(button[1]) >= 0x80):
        return 4
    if button[:1] == "A" and (len(button) == 1 or ord(button[1]) >= 0x80):
        return 5
    if any(ord(c) >= 0xf000 for c in button):
        return 3
    return 2


CATEGORIES = 8	# ui_settings.py's TABLE: Wi-Fi ... System (Games: the list of games, round 2's run 2)


def one(platform, lang, name, screen, steps, bar, env=None, cats_all=False, ends=False):
    platform_lang = "%s %s" % (platform, lang)
    log = run(platform, lang, steps, env)
    if ends:
        past = re.findall(r"\] D ui-check: screen -?\d+: list .*: down past .*, the window moved (\d+) px", log)
        if not past or any(int(m) <= 0 for m in past):
            failures.append("%s %s: no press past the last row measured (the rows under it): %s" %
                            (platform_lang, name, past))
        for m in re.finditer(r"\] D settings: rows of (?:System|Система): (.*)", log):
            if "Platform" in m.group(1) or "Платформа" in m.group(1):
                failures.append("%s %s: a Platform row (round 4: none)" % (platform_lang, name))
    if cats_all:
        seen = set(re.findall(r"\] D settings: rows of ([^:]+):", log))
        if len(seen) < CATEGORIES:
            failures.append("%s %s: %d categories measured of %d: %s" % (platform_lang, name, len(seen),
                                                                         CATEGORIES, sorted(seen)))
    for line in set(re.findall(r"\] D footer: (.*)", log)):
        ranks = [rank(h.split(" ")[0]) for h in line.split(" | ") if h]
        if ranks != sorted(ranks):
            failures.append("%s %s: the hints out of order: %s" % (platform_lang, name, line))
    # round 3: the quick menu's rows of one height, its window whole rows;
    # the games' space over their list, not rows of it, the list whole games
    if name.startswith("quick menu"):
        q = re.findall(r"\] D quick: rows of (\d+) px, the window (\d+) px", log)
        odd = re.findall(r"\] W quick: (.*)", log)
        if not q or odd or any(int(w) % int(r) for r, w in q):
            failures.append("%s %s: the quick menu's rows not of one height or its window not whole rows: %s %s"
                            % (platform_lang, name, q[:1], odd[:2]))
    if "games" in name and screen == "settings":
        sp = re.findall(r"\] D settings-games: the space (\d+) px over the list, (\d+) games of (\d+) px", log)
        if not sp or any(int(h) <= 0 or int(n) < 2 for h, n, _ in sp):
            failures.append("%s %s: the space not over the list of whole games: %s" % (platform_lang, name, sp[:2]))
    checks = [m for m in CHECK.finditer(log) if int(m.group(1)) == SCREEN[screen]]
    problems = PROBLEM.findall(log)
    bars = max((int(m.group(4)) for m in checks), default=0)
    rows = max((int(m.group(3)) for m in checks), default=0)
    # round 3's review: every step of the arrows measured (list.c logs each
    # one it checked: its list's, or the rows of a screen's own), so "0
    # problems" is a count of steps, the window's moves among them
    steps = [a or b for a, b in STEP.findall(log)]
    moves = sum(1 for m in steps if int(m) != 0)
    print("%s %-28s %3d checks, up to %3d rows, bar %s, %4d steps, %3d moves, %d problems" %
          (platform_lang, name, len(checks), rows, "seen" if bars else "never", len(steps), moves, len(problems)))
    totals[0] += len(steps)
    totals[1] += moves
    totals[2] += len(problems)
    if bar and not steps:
        failures.append("%s %s: the list is longer than its window, no step measured" % (platform_lang, name))
    for p in sorted(set(problems)):
        failures.append("%s %s: %s" % (platform_lang, name, p))
    if not checks or not any(int(m.group(2)) for m in checks):
        failures.append("%s %s: no list measured on screen %d" % (platform_lang, name, SCREEN[screen]))
    if bar and not bars:
        failures.append("%s %s: the list is longer than its window, no bar seen" % (platform_lang, name))


setup()
games40()
for pf in PLATFORMS:
    big = pf != "pc-mem"
    # every category: into its rows, down and up, B back to the
    # categories (Left on a slider would change it: B-1's review), the next
    cats = []
    for i in range(CATEGORIES):
        cats += ["right wait:200", keys("down", 14), keys("up", 14), "b wait:200", "down wait:200"]
    scene(pf, "settings", "settings", [("ctl", "open settings")] + cats, True, cats_all=True)
    # long values (B-1's review: a value cut to its first line): the
    # device's model, the adapter's, a network's name, a device's; the
    # System's last item with information after it on 480x320
    LONG = {"BARE_APP_SIM_MODEL": "ODROID-GO Advance Black Edition",
            "BARE_APP_SIM_BT_MODEL": "Realtek Semiconductor Corp. 802.11ax WLAN Adapter",
            "BARE_APP_SIM_WIFI_LONG": "1", "BARE_APP_SIM_BT_LONG": "1"}
    scene(pf, "settings, long values", "settings", [("ctl", "open settings")] + cats, True, LONG, cats_all=True)
    # round 4, the user's recording (Settings > System): down to the last
    # row to focus (a step: the window by a row at most), on past it (the
    # information under it a row a press, the focus stays), on (nothing:
    # the settings' panel is not round), up to the first and on; the
    # model's row under the last one (LONG); the rows the GO Ultra has (the
    # device in a browser, copies of saves, a report, the update)
    web = os.path.join(WORK, "web")
    SYSTEM = dict(LONG, BARE_APP_BACKUP="/bin/true", BARE_APP_REPORT="/bin/true", BARE_APP_AB_STATE="/bin/true",
                  BARE_APP_SYSTEM_UPDATE="/bin/true", BARE_APP_UPDATE_DIRS=os.path.join(WORK, "none"),
                  BARE_APP_WEB_PIN=os.path.join(web, "pin"), BARE_APP_WEB_SERVICE=os.path.join(web, "S43web"),
                  BARE_APP_WEB_PIDFILE=os.path.join(web, "pid"), BARE_APP_WEB_MODE_FILE=os.path.join(web, "mode"),
                  BARE_APP_WEB_UDC=os.path.join(web, "udc"), BARE_APP_WEB_CARD_RW=os.path.join(web, "card"),
                  BARE_APP_WEB_WIFI="nosuchif")
    scene(pf, "settings, the system, its end", "settings",
          [("ctl", "open settings"), keys("down", 7), "right wait:300", keys("down", 14), keys("up", 14)],
          True, SYSTEM, ends=True)
    scene(pf, "quick menu", "settings", [("ctl", "open settings"), "f6:100 wait:400", keys("down", 10),
                                         keys("up", 10)], not big)
    scene(pf, "quick menu over a game", "game", [("ctl", "launch Game 01"), ("sleep", 1.0), "f6:100 wait:400",
                                                 keys("down", 10)], not big)
    # every row the GO Ultra has (brightness, volume, output, Wi-Fi,
    # Bluetooth, monitor, battery, power; close over a game), down to the
    # end and back: the window as full as it can be (R9) on home, in the
    # library, over a game
    FULL = {"BARE_APP_SIM_BATTERY": os.path.join(WORK, "sys", "battery"),
            "BARE_APP_SIM_BACKLIGHT": os.path.join(WORK, "sys", "backlight")}
    scene(pf, "quick menu, every row, home", "home", ["f6:100 wait:400", keys("down", 10), keys("up", 10)],
          True, FULL)
    scene(pf, "quick menu, every row, library", "library", ["right wait:150 right wait:150 right wait:150 a wait:800",
                                                            "f6:100 wait:400", keys("down", 10), keys("up", 10)],
          True, FULL)
    scene(pf, "quick menu, every row, game", "game", [("ctl", "launch Game 01"), ("sleep", 1.0), "f6:100 wait:400",
                                                       keys("down", 11), keys("up", 11)], True, FULL)
    scene(pf, "wifi", "wifi", [("ctl", "open wifi"), ("sleep", 1.0), keys("down", 12), keys("up", 12)], True)
    scene(pf, "bluetooth", "bluetooth", [("ctl", "open bluetooth"), ("sleep", 3.0), keys("down", 14),
                                         keys("up", 14)], True)
    # B4: the groups on made-up lists: none, one, more than the ctx holds
    # with names too long for a row and the list changing while it is
    # shown (a scan every 0.6 s: rows move between places and groups), no
    # adapter
    scene(pf, "wifi, no networks", "wifi", [("ctl", "open wifi"), ("sleep", 1.0), keys("down", 3)], False,
          {"BARE_APP_SIM_WIFI_NETS": "0"})
    scene(pf, "wifi, one network", "wifi", [("ctl", "open wifi"), ("sleep", 1.0), keys("down", 3), keys("up", 3)],
          False, {"BARE_APP_SIM_WIFI_NETS": "1"})
    scene(pf, "wifi, 30 long names changing", "wifi", [("ctl", "open wifi"), ("sleep", 1.0), keys("down", 20),
                                                       ("sleep", 2.0), keys("up", 8), ("sleep", 1.5), keys("down", 4),
                                                       keys("up", 20)], True,
          {"BARE_APP_SIM_WIFI_NETS": "30", "BARE_APP_SIM_WIFI_LONG": "1", "BARE_APP_SIM_WIFI_CHURN": "1"})
    scene(pf, "wifi, no adapter", "wifi", [("ctl", "open wifi"), ("sleep", 1.0), keys("down", 2)], False,
          {"BARE_APP_SIM_NO_WIFI": "1"})
    scene(pf, "bluetooth, nothing", "bluetooth", [("ctl", "open bluetooth"), ("sleep", 2.0), keys("down", 2)],
          False, {"BARE_APP_SIM_BT_DEVS": "0"})
    scene(pf, "bluetooth, long names", "bluetooth", [("ctl", "open bluetooth"), ("sleep", 2.0), keys("down", 14),
                                                     keys("up", 14)], True, {"BARE_APP_SIM_BT_LONG": "1"})
    scene(pf, "bluetooth, no adapter", "bluetooth", [("ctl", "open bluetooth"), ("sleep", 1.0), keys("down", 2)],
          False, {"BARE_APP_SIM_BT_NO_ADAPTER": "1"})
    scene(pf, "files, the panel", "files", [("ctl", "open files"), keys("down", 34), keys("up", 34)], True)
    scene(pf, "files, the menu", "files", [("ctl", "open files"), "down wait:200 x wait:400",
                                           keys("down", 14), keys("up", 14), "b wait:300"], not big)
    # the review's: a file in a folder, the other panel elsewhere (Copy and
    # Move too: 10 items, 9 seen on 854x480 thanks to the menu's padding)
    scene(pf, "files, the menu in a folder", "files", [("ctl", "open files"), "down wait:200 a wait:500",
                                                       "down wait:200 x wait:400", keys("down", 12),
                                                       keys("up", 12), "b wait:300"], True)
    scene(pf, "tasks", "tasks", [("ctl", "open tasks"), ("sleep", 1.5), keys("down", 40), "x wait:600",
                                 keys("down", 20), keys("up", 60)], True)
    # the settings' list of games (round 2's run 2): 40 games with long names, the
    # space rows, sizes coming one by one, down to the end and back; a game's data
    GAMES40 = {"BARE_APP_NATIVE_DIRS": os.path.join(WORK, "games40"), "BARE_APP_CARD_DIR": WORK,
               "BARE_APP_DATA_DIR": WORK, "BARE_APP_CARD_STAMPS": os.path.join(WORK, "none"),
               "BARE_APP_GAMES_COUNT_GAP_MS": "50"}
    scene(pf, "settings, the list of games", "settings",
          [("ctl", "open settings"), keys("down", 5), "right wait:300", keys("down", 44), ("sleep", 2.0),
           keys("up", 44)], True, GAMES40)
    # round 3, the user's recording: down 4, up 4, down 4 near the list's
    # start (the space over the list, not rows of it: no jumps)
    scene(pf, "settings, the games, the user's path", "settings",
          [("ctl", "open settings"), keys("down", 5), "right wait:300", ("sleep", 3.0), keys("down", 4),
           keys("up", 4), keys("down", 4)], True, GAMES40)
    # the review: the sizes come (and the list is put in order by size once)
    # while the arrows go: a reorder is not a step's move (no false alarm)
    scene(pf, "settings, the games, sizes during steps", "settings",
          [("ctl", "open settings"), keys("down", 5), "right wait:300", keys("down", 8), keys("up", 8),
           keys("down", 8), keys("up", 8), keys("down", 8), keys("up", 8)], True,
          dict(GAMES40, BARE_APP_GAMES_COUNT_GAP_MS="150"))
    scene(pf, "a game's data", "options",
          [("ctl", "open settings"), keys("down", 5), "right wait:300", keys("down", 3), "a wait:900",
           keys("down", 6), keys("up", 6)], False, GAMES40)
    scene(pf, "options", "options", [("ctl", "options Game 01"), ("sleep", 0.5), keys("down", 10),
                                     keys("up", 10)], False)
    # the controls: the options' first row (Y on the first tile: home is
    # built again with the games 2 s after the start)
    scene(pf, "controls", "controls", ["wait:2500 y wait:900 a wait:800", keys("down", 45), keys("up", 6)], True)
    # the sticks there (the script declares a stick it moves): their tune
    scene(pf, "input test, its tune", "input", ["lx=0 ly=0 rx=0 ry=0", ("ctl", "open input"),
                                                 "x wait:100 x wait:400",
                                                 keys("down", 12), keys("up", 12)], not big)
    scene(pf, "memory calibration", "memcal", [("ctl", "open memcal"), keys("down", 6), keys("up", 6)], False)
    scene(pf, "update", "update", [("ctl", "open update"), keys("down", 6), keys("up", 6)], False)
    # round 4: files to install and the spare system (the last row to focus
    # under notes and versions: its step is a step, measured)
    scene(pf, "update, files and the spare", "update", [("ctl", "open update"), ("sleep", 1.0), keys("down", 6),
                                                         keys("up", 6)], False, update_env())
    scene(pf, "install", "install", [("ctl", "open install"), keys("down", 6)], False)
    scene(pf, "the device in a browser", "web", [("ctl", "open web"), keys("down", 6), keys("up", 6)], False)
    # all its rows (round 2's R5: the mode, the PIN, Wi-Fi, the cable, the server)
    web = os.path.join(WORK, "web")
    WEB = {"BARE_APP_WEB_PIN": os.path.join(web, "pin"), "BARE_APP_WEB_SERVICE": os.path.join(web, "S43web"),
           "BARE_APP_WEB_PIDFILE": os.path.join(web, "pid"), "BARE_APP_WEB_MODE_FILE": os.path.join(web, "mode"),
           "BARE_APP_WEB_UDC": os.path.join(web, "udc"), "BARE_APP_WEB_CARD_RW": os.path.join(web, "card"),
           "BARE_APP_WEB_WIFI": "nosuchif"}
    scene(pf, "the device in a browser, its server", "web", [("ctl", "open web"), keys("down", 6), keys("up", 6)],
          False, WEB)
    scene(pf, "battery, usage", "battery", [("ctl", "open battery"), "r1 wait:200 r1 wait:200",
                                            keys("down", 30), keys("up", 30)], False)
    # Settings > Devices (Wi-Fi, Bluetooth, Screen, Sound above it): the
    # motion sensor, its second row
    scene(pf, "motion sensor", "motion", [("ctl", "open settings"), keys("down", 4), "right wait:200",
                                          keys("down", 1), "a wait:600", keys("down", 4), keys("up", 4)], False)

print("TOTAL %d steps, %d moves of the window, %d problems" % tuple(totals))
if not os.environ.get("UI_LISTS_KEEP"):
    shutil.rmtree(WORK, ignore_errors=True)
if failures:
    print("\n".join("FAIL " + f for f in failures))
    sys.exit(1)
print("ok")
