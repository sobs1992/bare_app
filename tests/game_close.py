#!/usr/bin/env python3
"""
Invariant 13 (docs/ARCHITECTURE.md, the close of a game; the plan's B8):
a game is closed only by the player's "Close" and one way for all
(view_game_close(): SIGTERM, the game's stop_wait, then SIGKILL), and its
tile is an ordinary one at once however it ended.

Runs bare_app (-p pc-mem, -v, English) with a scripted gamepad and games of
tests/fake_game.c (game.ini [env]: FAKE_GAME_SAVE, written on SIGTERM as a
game keeps its settings; FAKE_GAME_HANG=1, deaf to SIGTERM;
FAKE_GAME_CRASH_FRAMES, crashing by itself), and reads its log:

  "D dialog: Close Game 00? / Close"   the question asked
  "I view: closing the game (minimised|in front)"   view_game_close()
  "fake: SIGTERM, saving"              the game ended as before (saved)
  "D footer: Y Options | X Close | A Resume"   the hints of home's tile

The matrix: (X on the minimised tile, the quick menu over the game, the
task manager, the FIFO, another game started over it) x (Cancel or B,
Close) x (a game that ends on SIGTERM, one that hangs, one that crashed by
itself in front or minimised); and F6 held over a game closes nothing, X on
a tile that is not minimised asks nothing. After every close: no game
left (state.json running null), the hints of the tile without X Close.

usage: game_close.py BARE_APP FAKE_GAME WORKDIR
"""
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time

import uicheck

BARE_APP, FAKE, WORK = sys.argv[1:4]
failures = []
cases = 0


def bench_copy():
    """the stress test with a stub (the fake game) in place of bare_app_bench:
    a copy of bare_app beside it (game_proc_sibling()); None without one"""
    with open(BARE_APP, "rb") as f:
        if b"bare_app_bench" not in f.read():
            return None
    d = os.path.join(os.path.dirname(os.path.abspath(WORK)), os.path.basename(WORK) + "-bench")
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    shutil.copy(BARE_APP, os.path.join(d, "bare_app"))
    shutil.copy(FAKE, os.path.join(d, "bare_app_bench"))
    return os.path.join(d, "bare_app")


BENCH = bench_copy()


def make_games(games):
    """games: [(dir, name, env dict, extra ini lines)]"""
    root = os.path.join(WORK, "games")
    shutil.rmtree(root, ignore_errors=True)
    for d, name, env, extra in games:
        os.makedirs(os.path.join(root, d))
        with open(os.path.join(root, d, "game.ini"), "w") as f:
            f.write("name = %s\nexe = %s\n%s" % (name, FAKE, extra))
            if env:
                f.write("[env]\n" + "".join("%s = %s\n" % kv for kv in env.items()))
    return root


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


def run(games, steps, bare_app=None):
    """steps: script words, ("ctl", line), ("sleep", s); the log and the state"""
    global cases
    cases += 1
    shutil.rmtree(WORK, ignore_errors=True)
    os.makedirs(os.path.join(WORK, "home"))
    root = make_games(games)
    env = dict(os.environ)
    env.update({
        "HOME": os.path.join(WORK, "home"),
        "BARE_APP_CONFIG": os.path.join(WORK, "bare_app.conf"),
        "BARE_APP_CTL": os.path.join(WORK, "ctl"),
        "BARE_APP_NATIVE_DIRS": root,
        "BARE_APP_NATIVE_DATA": os.path.join(WORK, "data"),
        "BARE_APP_WINE_GAMES": os.path.join(WORK, "none"),
        "BARE_APP_RUN": os.path.join(WORK, "run"),
        "BARE_APP_LANG": "en",
    })
    env.update(uicheck.ENV)
    env.pop("BARE_APP_SHOT", None)
    logpath = os.path.join(WORK, "log")
    with open(logpath, "w") as log:
        p = subprocess.Popen([bare_app or BARE_APP, "--platform", "pc-mem", "-v"], stdin=subprocess.PIPE,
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
            elif isinstance(st, tuple) and st[0] == "kill-game":
                # the game's process killed from outside (the OOM killer, a
                # shell): it ends by itself, minimised
                try:
                    with open(os.path.join(WORK, "run", "state.json")) as f:
                        os.kill(json.load(f)["pid"], signal.SIGKILL)
                except (OSError, ValueError, KeyError):
                    failures.append("no game to kill")
                time.sleep(1.0)
            else:
                try:
                    p.stdin.write((st + "\n").encode())
                    p.stdin.flush()
                except BrokenPipeError:
                    failures.append("bare_app ended before the steps were done")
                    break
                time.sleep(script_ms(st) / 1000 + 0.05)
        time.sleep(1.2)		# state.json: once a second
        state = None
        try:
            with open(os.path.join(WORK, "run", "state.json")) as f:
                state = json.load(f)
        except (OSError, ValueError):
            pass
        p.send_signal(signal.SIGTERM)
        try:
            p.wait(15)
        except subprocess.TimeoutExpired:
            p.kill()
            failures.append("bare_app did not end")
    with open(logpath, errors="replace") as f:
        log = f.read()
    uicheck.verify("run %d" % cases, log, failures)
    return log, state


def count(log, text):
    return log.count(text)


def footers(log):
    return re.findall(r"\] D footer: (.*)", log)


def expect(name, cond, why):
    print("%-58s %s" % (name, "ok" if cond else "FAIL: " + why))
    if not cond:
        failures.append("%s: %s" % (name, why))


def closed_well(name, log, state, how="minimised", saved=None):
    """one close the player's way; the tile ordinary after it"""
    f = footers(log)
    expect(name + ": closed once, " + how, count(log, "closing the game (%s)" % how) == 1,
           "closes logged: %d" % count(log, "closing the game"))
    expect(name + ": no game left", state is not None and state.get("running") is None,
           "state.json: %s" % state)
    expect(name + ": the tile's hints without X", f and "X Close" not in f[-1] and "Resume" not in f[-1],
           "last footer: %s" % (f[-1] if f else None))
    if saved:
        # by the close, not by bare_app's own end ("main: signal 15")
        before = log.split("main: signal 15")[0]
        after_close = before.split("closing the game", 1)[-1] if "closing the game" in before else ""
        expect(name + ": the game saved as it ended (SIGTERM)", os.path.exists(saved) and
               "fake: SIGTERM, saving" in after_close, "no SIGTERM after the close, before the end")


START = "wait:2500 a wait:1500"		# home has its games 2 s after the start: the first tile
MINIMISE = "f5 wait:1200"
DIALOG = "x wait:700"
CLOSE = "down wait:300 a wait:2500"	# Cancel is focused: down to Close
QUICK_CLOSE = "f6:100 wait:700 up wait:300 up wait:300 a wait:1800"	# the rows round: Power, then Close
save = lambda: os.path.join(WORK, "saved")

# 1. X on the minimised tile: B (cancel) keeps it, Close closes it
G = [("g00", "Game 00", {"FAKE_GAME_SAVE": os.path.join(WORK, "saved")}, "")]
log, state = run(G, [START, MINIMISE, DIALOG, "b wait:700", DIALOG, "a wait:1000", DIALOG, CLOSE])
f = footers(log)
expect("X on the minimised tile: its hints", any("X Close" in l and "A Resume" in l for l in f),
       "no footer with X Close and A Resume: %s" % f[-5:])
expect("X on the minimised tile: the question, 3 times", count(log, "D dialog: Close Game 00?") == 3,
       "%d dialogs" % count(log, "D dialog: Close Game 00?"))
closed_well("X on the minimised tile, B then Cancel then Close", log, state, saved=save())

# 2. X on a tile not minimised: nothing asked, no X hint
log, state = run(G, ["wait:2500 x wait:800"])
expect("X on an ordinary tile: no question", count(log, "D dialog:") == 0, "a dialog was asked")
f = footers(log)
expect("X on an ordinary tile: no X hint", f and all("X " not in l for l in f[-2:]), "footer %s" % f[-2:])

# 3. the quick menu over the game: Cancel back to the game, Close closes it
log, state = run(G, [START, QUICK_CLOSE, "b wait:1500", QUICK_CLOSE, CLOSE])
expect("quick menu: the question asked twice", count(log, "D dialog: Close Game 00?") == 2,
       "%d dialogs" % count(log, "D dialog: Close Game 00?"))
expect("quick menu: Cancel goes back to the game", re.search(r"\] I view: \S+ back", log) is not None,
       "the game did not come back")
closed_well("quick menu, B then Close", log, state, saved=save())

# 4. F6 held over a game: nothing closes, nothing is said
log, state = run(G, [START, "f6:2300 wait:800", "b wait:1500"])
expect("F6 held over a game: no close", count(log, "closing the game") == 0, "it closed")
# B after the hold reached the game, which ended by itself: no close, no
# game left when the test looks (bare_app still running; B-1's review:
# "exit status 0" is logged by bare_app's own end too)
expect("F6 held over a game: the game went on (B ended it itself)",
       state is not None and state.get("running") is None and count(log, "closing the game") == 0,
       "state %s" % state)

# 4b. X on another game's tile while one is minimised: nothing (B-1's review)
G2 = G + [("g01", "Game 01", {}, "")]
log, state = run(G2, [START, MINIMISE, "right wait:300 x wait:800"])
expect("X on another tile, one minimised: no question", count(log, "D dialog:") == 0, "a dialog was asked")
expect("X on another tile, one minimised: it still runs", state is not None and state.get("running") == "g00",
       "state %s" % state)

# 5. a game deaf to SIGTERM: killed after its stop_wait, the tile ordinary
GH = [("g00", "Game 00", {"FAKE_GAME_HANG": "1"}, "stop_wait = 800\n")]
log, state = run(GH, [START, MINIMISE, DIALOG, CLOSE])
expect("a hung game: killed after its stop_wait", "the game does not stop, killing it" in log,
       "no kill in the log")
closed_well("a hung game, X Close", log, state)

# 6. a game that crashed in front: its error, then home's tile ordinary
log, state = run(G, [START, "r1 wait:2000", "b wait:1500"])
f = footers(log)
expect("crashed in front: the error screen", "the launch failed" in log, "no error screen")
expect("crashed in front: the tile ordinary", f and "X Close" not in f[-1] and "Resume" not in f[-1],
       "last footer %s" % (f[-1] if f else None))
expect("crashed in front: no game left", state is not None and state.get("running") is None, "state %s" % state)

# 7. a game minimised that crashed by itself (the task manager runs it)
GC = [("g00", "Game 00", {"FAKE_GAME_CRASH_FRAMES": "150"}, "")]
log, state = run(GC, ["wait:2500 a wait:700", MINIMISE, ("ctl", "open tasks"), ("sleep", 3.5), "b wait:1500"])
f = footers(log)
expect("crashed minimised: it crashed", "crashing by itself" in log, "it did not crash")
expect("crashed minimised: the task manager's Y went", any("Y Close the game" in l for l in f) and
       "Y Close the game" not in [l for l in f if "Threads" in l or "Processes" in l][-1],
       "task footers %s" % [l for l in f if "Scroll" in l][-3:])
expect("crashed minimised: home's tile ordinary at once", f and "X Close" not in f[-1] and "Resume" not in f[-1],
       "last footer %s" % (f[-1] if f else None))

# 8. the task manager's Y: B keeps it, Close closes it
log, state = run(G, [START, MINIMISE, ("ctl", "open tasks"), ("sleep", 1.0), "y wait:700 b wait:700",
                     "y wait:700", CLOSE, "b wait:1500"])
expect("task manager: the question twice", count(log, "D dialog: Close Game 00?") == 2,
       "%d dialogs" % count(log, "D dialog: Close Game 00?"))
closed_well("task manager, B then Close", log, state, saved=save())

# 9. the FIFO's quit-game of a minimised game
log, state = run(G, [START, MINIMISE, ("ctl", "quit-game"), ("sleep", 1.5)])
closed_well("FIFO quit-game, minimised", log, state, saved=save())

# 10. the FIFO's quit-game of the game in front
log, state = run(G, [START, ("ctl", "quit-game"), ("sleep", 1.5)])
closed_well("FIFO quit-game, in front", log, state, how="in front", saved=save())

# 12. a minimised game killed from outside while home is shown: the tile at once
log, state = run(G, [START, MINIMISE, ("kill-game",), ("sleep", 1.0)])
f = footers(log)
expect("killed minimised: no game left", state is not None and state.get("running") is None, "state %s" % state)
expect("killed minimised: home's tile ordinary at once", f and "X Close" not in f[-1] and "Resume" not in f[-1],
       "last footer %s" % (f[-1] if f else None))

# 11. another game over the minimised one: "close it and start?"
G2 = G + [("g01", "Game 01", {}, "")]
log, state = run(G2, [START, MINIMISE, "right wait:300 a wait:700", "down wait:300 a wait:2500"])
expect("another game: asked to close the minimised one", "D dialog: Game 00 is minimised." in log,
       "no question")
expect("another game: the minimised one closed the one way", count(log, "closing the game (minimised)") == 1 and
       "fake: SIGTERM, saving" in log.split("main: signal 15")[0], "not closed by view_game_close()")
expect("another game: the other one runs", state is not None and state.get("running") == "g01",
       "state %s" % state)

# 13. the task manager's question when the game ends under it (closed by
# the FIFO): it goes, its Close then closes nothing (B-1's review)
log, state = run(G2, [START, MINIMISE, ("ctl", "open tasks"), ("sleep", 1.0), "y wait:700",
                      ("ctl", "quit-game"), ("sleep", 1.0), "down wait:300 a wait:1500"])
expect("task manager: the question goes with the game", "D dialog: taken away" in log, "it stayed")
expect("task manager: one close only (the FIFO's)", count(log, "closing the game") == 1,
       "%d closes" % count(log, "closing the game"))

# 14. a game started before home has its tiles (the FIFO at once): the
# quick menu's Close asks over home and closes it
log, state = run(G, [("ctl", "launch Game 00"), ("sleep", 1.0), QUICK_CLOSE, CLOSE])
closed_well("started before home, quick menu Close", log, state, saved=save())

# 15. home built again under the question (the FIFO's reload): one question,
# Close closes
log, state = run(G, [START, "f6:100 wait:700 up wait:300 up wait:300 a wait:200", ("ctl", "reload"),
                     ("sleep", 1.5), CLOSE])
closed_well("home built again, quick menu Close", log, state, saved=save())

# 17. Right held into the quick menu over a game (B-1's review): the game
# lets go of it when the menu comes, the menu gets none of it (no repeats
# changing a value), its release is nobody's
log, state = run(G, [START, ("ctl", "press right"), ("sleep", 0.4), "f6:100 wait:1500", ("ctl", "release right"),
                     ("sleep", 0.5), "b wait:800"])
downs, ups = count(log, "fake: button 3 down"), count(log, "fake: button 3 up")
expect("Right held into the quick menu: the game let go of it", downs >= 1 and ups == downs,
       "%d down, %d up" % (downs, ups))
expect("Right held into the quick menu: nothing changed there", "action set-brightness" not in log and
       "action set-volume" not in log, "a value changed")

# 16. a program without a tile (the stress test, a stub in its place): the
# quick menu's Close asks over the screen it was started from, Cancel
# back to it, Close closes; nothing is asked later over another game
if BENCH:
    bench_steps = [("ctl", "open settings"), "down wait:200 " * 7 + "right wait:300", None]
    log, _ = run(G2, bench_steps[:2], bare_app=BENCH)
    rows = re.findall(r"\] D settings: rows of System: (.*)", log)
    sys_rows = rows[-1].split(" | ") if rows else []
    if "Stress test" in sys_rows:
        to_bench = "down wait:200 " * sys_rows.index("Stress test") + "a wait:2000"
        log, state = run(G2, bench_steps[:2] + [to_bench, QUICK_CLOSE, "b wait:1500", QUICK_CLOSE, CLOSE,
                                                 ("ctl", "back"), ("ctl", "back"), ("sleep", 1.0),
                                                 "right wait:300 a wait:1500", MINIMISE, ("sleep", 1.5)],
                         bare_app=BENCH)
        expect("stress test: the quick menu's question asked twice", count(log, "D dialog: Close") == 2,
               "%d dialogs" % count(log, "D dialog: Close"))
        expect("stress test: Cancel back to it", re.search(r"\] I view: \S+ back", log) is not None,
               "not back")
        expect("stress test: closed once", count(log, "closing the game (minimised)") == 1,
               "%d closes" % count(log, "closing the game"))
        expect("stress test: nothing asked over the next game", count(log, "D dialog:") == 2,
               "%d dialogs in all" % count(log, "D dialog:"))
    else:
        expect("stress test: its row in System", False, "rows %s" % sys_rows)
else:
    print("stress test: this build has none (CONFIG_GAME_BENCH): not run")

shutil.rmtree(WORK, ignore_errors=True)
print("%d runs" % cases)
if failures:
    print("\n".join("FAIL " + f for f in failures))
    sys.exit(1)
print("ok")
