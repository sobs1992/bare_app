#!/usr/bin/env python3
"""
The power menu and the lock screen (round 2's R2, R3), through the real
entry (the power key by the input script):

  menu        held 1.8 s: the rows (no title: none in the code any more) Cancel, (Sleep, Restart where
              the platform has them), Turn off / Quit (a PC's: no poweroff); no Lock (round 4, the user's
              word: the lock screen comes after a short press only),
              the focus on Cancel; B closes it, A on Cancel closes it, nothing
              done either way; its footer "B Close, A Choose"
  lock        the menu's second row is not Lock and B on it locks nothing; the
              lock's one way, a short press (dark, locked) and another (on,
              locked): three presses of A unlock it
  dark        a short press with the lock screen on (the default): locked, a
              frame of it drawn, only then dark; a press: on, locked already
              (never locked after it came on: nothing else was on the display
              in between), three presses unlock it after it came on
  dark-nolock lock_screen=0: dark at once, on again, never locked

usage: power_lock.py BARE_APP WORKDIR [case...]
"""
import os
import re
import shutil
import signal
import subprocess
import sys
import time

import uicheck

BARE_APP, WORK = sys.argv[1:3]
CASES = sys.argv[3:]
failures = []


def expect(name, cond, why=""):
    why = str(why)
    print("%-72s %s" % (name, "ok" if cond else "FAIL: " + why), flush=True)
    if not cond:
        failures.append("%s: %s" % (name, why))


def run(tag, words, conf="", pf="pc-mem", lang="en"):
    work = os.path.join(WORK, tag)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(os.path.join(work, "home"))
    with open(os.path.join(work, "conf"), "w") as f:
        f.write(conf)
    env = dict(os.environ)
    env.update({"HOME": os.path.join(work, "home"), "BARE_APP_CONFIG": os.path.join(work, "conf"),
                "BARE_APP_CTL": os.path.join(work, "ctl"), "BARE_APP_NATIVE_DIRS": os.path.join(work, "games"),
                "BARE_APP_NATIVE_DATA": os.path.join(work, "data"),
                "BARE_APP_WINE_GAMES": os.path.join(work, "none"), "BARE_APP_RUN": os.path.join(work, "run"),
                "BARE_APP_LANG": lang})
    env.update(uicheck.ENV)
    env.pop("BARE_APP_SHOT", None)
    logpath = os.path.join(work, "log")
    with open(logpath, "w") as log:
        p = subprocess.Popen([BARE_APP, "--platform", pf, "-v"], stdin=subprocess.PIPE, stdout=log,
                             stderr=log, env=env)
        for _ in range(100):
            if os.path.exists(env["BARE_APP_CTL"]):
                break
            time.sleep(0.05)
        time.sleep(0.8)
        for w in words:
            if isinstance(w, tuple):
                with open(env["BARE_APP_CTL"], "w") as f:
                    f.write(w[1] + "\n")
                time.sleep(0.5)
                continue
            p.stdin.write((w + "\n").encode())
            p.stdin.flush()
            time.sleep(sum(int(x[5:]) if x.startswith("wait:") else int(x.split(":")[1]) + 150 if ":" in x
                           else 180 for x in w.split()) / 1000 + 0.1)
        time.sleep(0.4)
        p.send_signal(signal.SIGTERM)
        try:
            p.wait(10)
        except subprocess.TimeoutExpired:
            p.kill()
    with open(logpath, errors="replace") as f:
        log = f.read()
    uicheck.verify(tag, log, failures)
    return log


HOLD = "power:1800 wait:400"


def rows(log):
    return re.findall(r"D power: menu row: (.*)", log)


def menu():
    for pf in ("pc-mem", "pc-wide"):
        for lang in ("en", "ru"):
            tag = "menu-%s-%s" % (pf, lang)
            log = run(tag, [HOLD, ("ctl", "where"), "b wait:400", HOLD, "a wait:400"], pf=pf, lang=lang)
            first = rows(log)[:len(rows(log)) // 2]
            want = ["Cancel", "Quit"] if lang == "en" else ["Отмена", "Выход"]
            expect("%s: rows %s" % (tag, " / ".join(want)), first == want, str(first))
            w = re.findall(r'I where: .*focus \S+ "(.*?)"', log)
            expect("%s: the focus on Cancel" % tag, w and w[0] == want[0], str(w))
            footer = "D footer: B Close | A Choose" if lang == "en" else "D footer: B Закрыть | A Выбрать"
            expect("%s: its footer" % tag, footer in log, "footer")
            expect("%s: B and Cancel close it, nothing done" % tag,
                   log.count("power: menu: cancel") == 1 and "locked" not in log and "bye" in log and
                   "screen-off" not in log, str(re.findall(r"power: menu: .*", log)))


def lock():
    log = run("lock", [HOLD, "down wait:300", ("ctl", "where"), "b wait:400", "power wait:800", "power wait:800",
                       "a wait:200 a wait:200 a wait:600"])
    w = re.findall(r'I where: .*focus \S+ "(.*?)"', log)
    i_locked = log.find("] I view: locked")
    expect("lock: no Lock in the power menu", "Lock" not in rows(log) and w and w[0] == "Quit" and
           "power: menu: lock" not in log, "%s %s" % (rows(log), w))
    expect("lock: B closes the menu, nothing chosen, locked only by the short press",
           "power: menu: " not in log and log.find("the screen goes dark") > i_locked > log.find("I where:"),
           str(re.findall(r"view: .*lock.*|power: menu: .*", log)))
    expect("lock: a short press locks, three presses of A unlock it", "the screen goes dark (locked)" in log and
           "] I view: unlocked" in log, str(re.findall(r"view: .*", log)))


def dark():
    log = run("dark", ["power wait:800", "power wait:800", "a wait:200 a wait:200 a wait:600"])
    i_locked = log.find("] I view: locked")
    i_frame = log.find("a frame drawn for what waited for it", i_locked)
    i_dark = log.find("the screen goes dark (locked)")
    i_on = log.find("the screen comes on (locked)")
    i_unlock = log.find("] I view: unlocked")
    expect("dark: locked, its frame drawn, then dark", 0 <= i_locked < i_frame < i_dark,
           "%d %d %d" % (i_locked, i_frame, i_dark))
    expect("dark: on again under the lock screen, locked once", i_dark < i_on and
           log.count("] I view: locked") == 1 and "action screen-off 1" in log[i_frame:i_on],
           "%d %d %d" % (i_dark, i_on, log.count("] I view: locked")))
    expect("dark: unlocked after it came on", i_on < i_unlock, "%d %d" % (i_on, i_unlock))


def dark_nolock():
    log = run("dark-nolock", ["power wait:800", "power wait:800", "a wait:300"], conf="lock_screen=0\n")
    expect("dark-nolock: dark and on, never locked", "the screen goes dark" in log and
           "the screen comes on" in log and "locked" not in log, str(re.findall(r"view: the screen.*", log)))


ALL = {"menu": menu, "lock": lock, "dark": dark, "dark-nolock": dark_nolock}
for name in CASES or ALL:
    ALL[name]()
if failures:
    print("\n%d failed:\n  %s" % (len(failures), "\n  ".join(failures)))
    sys.exit(1)
print("all passed")
