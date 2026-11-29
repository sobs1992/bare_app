#!/usr/bin/env python3
"""
The USB disk screen (round 2's R1: on OGU1 the card went to the computer and
back five times in 50 s; giving it took 5 s with nothing on the screen, B
pressed meanwhile closed the screen once it was given, home was built with
the card away). The model (ctl_usb_disk.c, screens/usb_disk.c): off ->
giving -> with the computer -> taking back -> off, or could not be given /
ejected; one command at a time in the background; while one runs (and until
control has answered what the screen posted) no button does anything and
none waits. Through the real entry (FIFO "open usb-disk" = home's round
button, presses by the input script) with tests/fake_usb_disk.sh, which
takes 2 s to give and 1 s to take back and moves a copy of the games away
while given:

  burst       A, B, A, B... every 0.3 s and A held 2.5 s while it is given:
              one start, no stop, the screen stays, "dropped" in the log
  b-twice     with the computer: B says to eject first, B again within a
              second does nothing, B 1.3 s later takes it back (one stop),
              the screen closes itself, home has its games again and the
              focus on the USB disk's round button
  fifo-burst  B (A after an eject) four times at once, quicker than control
              answers: one action posted, one command
  b-late      B, then B again after more than 3 s: asked again, nothing
              taken back
  no-host     no computer on the cable: B takes it back at once, the screen
              goes
  busy        a game holds the card: start answers busy (retried), the
              screen says so; A again with the card free gives it
  eject       the computer ejects it: taken back by itself, the screen says
              so and stays; B goes, no second stop
  back        the screen left (FIFO back) while it is being given: given,
              then taken back, once each; home says the card is away until
              it is back, then shows the games
  texts       each state's words whole (BARE_APP_UI_CHECK) on 480x320 and
              854x480, in English and Russian
  unavailable no command: the screen says so, B goes

usage: usb_disk.py BARE_APP WORKDIR [case...]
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
FAKE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fake_usb_disk.sh")
failures = []


def expect(name, cond, why=""):
    why = str(why)
    print("%-72s %s" % (name, "ok" if cond else "FAIL: " + why), flush=True)
    if not cond:
        failures.append("%s: %s" % (name, why))


def run(tag, steps, env_extra=None, cmd=True, pf="pc-mem", lang="en", again=False, kill=False, conf="",
        quit_s=15, hung=False):
    """steps: script words, ("ctl", line[, s]), ("sleep", s), ("touch"/"rm", name in the
    fake's directory); the log and the calls of the command. again: the
    work of the run of that tag before kept (a bare_app started anew over
    what the one before left); kill: SIGKILL, not SIGTERM (nothing taken
    back); conf: the settings file's text"""
    work = os.path.join(WORK, tag)
    usb = os.path.join(work, "usb")
    games = os.path.join(usb, "games")	# inside the fake's directory: it may move it
    if not again:
        shutil.rmtree(work, ignore_errors=True)
        os.makedirs(os.path.join(work, "home"))
        for d, name in (("g1", "Game One"), ("g2", "Game Two")):
            os.makedirs(os.path.join(games, d))
            with open(os.path.join(games, d, "game.ini"), "w") as f:
                f.write("name = %s\nexe = /bin/true\n" % name)
    with open(os.path.join(work, "conf"), "w") as f:
        f.write(conf)
    env = dict(os.environ)
    env.update({"HOME": os.path.join(work, "home"), "BARE_APP_CONFIG": os.path.join(work, "conf"),
                "BARE_APP_CTL": os.path.join(work, "ctl"), "BARE_APP_NATIVE_DIRS": games,
                "BARE_APP_NATIVE_DATA": os.path.join(work, "data"),
                "BARE_APP_WINE_GAMES": os.path.join(work, "none"), "BARE_APP_RUN": os.path.join(work, "run"),
                "BARE_APP_LANG": lang, "FAKE_USB_DIR": usb, "FAKE_USB_GAMES": games,
                "BARE_APP_USB_DISK": FAKE if cmd else os.path.join(work, "no-such-command")})
    env.update(uicheck.ENV)
    env.update(env_extra or {})
    env.pop("BARE_APP_SHOT", None)
    logpath = os.path.join(work, "log2" if again else "log")
    calls_path = os.path.join(usb, "calls")
    calls_at = os.path.getsize(calls_path) if again and os.path.exists(calls_path) else 0
    with open(logpath, "w") as log:
        p = subprocess.Popen([BARE_APP, "--platform", pf, "-v"], stdin=subprocess.PIPE, stdout=log,
                             stderr=log, env=env)
        for _ in range(100):
            if os.path.exists(env["BARE_APP_CTL"]):
                break
            time.sleep(0.05)
        time.sleep(0.8)
        for st in steps:
            if isinstance(st, tuple):
                if st[0] == "ctl":
                    with open(env["BARE_APP_CTL"], "w") as f:
                        f.write(st[1] + "\n")
                    time.sleep(st[2] if len(st) > 2 else 0.5)
                elif st[0] == "sleep":
                    time.sleep(st[1])
                elif st[0] == "fifo":	# lines written at once: read together by the view
                    with open(env["BARE_APP_CTL"], "w") as f:
                        f.write("".join(l + "\n" for l in st[1]))
                    time.sleep(0.3)
                elif st[0] == "touch":
                    open(os.path.join(usb, st[1]), "w").close()
                elif st[0] == "rm":
                    os.unlink(os.path.join(usb, st[1]))
            else:
                p.stdin.write((st + "\n").encode())
                p.stdin.flush()
        time.sleep(0.5)
        with open(env["BARE_APP_CTL"], "w") as f:
            f.write("where\n")
        time.sleep(0.5)
        # what was called before quitting (which takes it back too)
        before = open(calls_path).read()[calls_at:] if os.path.exists(calls_path) else ""
        p.send_signal(signal.SIGKILL if kill else signal.SIGTERM)
        try:
            p.wait(quit_s)
        except subprocess.TimeoutExpired:
            p.kill()
    with open(logpath, errors="replace") as f:
        log = f.read()
    calls = [l.split()[1:] for l in before.splitlines() if l.strip()]
    # one command at a time: each begins after the one before has ended
    open_ = None
    for c in calls:
        if c[1] == "begin":
            if open_:
                failures.append("%s: %s began while %s ran" % (tag, c[0], open_))
            open_ = c[0]
        else:
            open_ = None
    if not kill and not hung and (os.path.isdir(games + ".away") or not os.path.isdir(games)):
        failures.append("%s: the games not back after quitting" % tag)
    uicheck.verify(tag, log, failures)
    return log, calls, games


OPEN = "down wait:300 a"	# home's first round button, as the player does


def count(calls, what):
    return sum(1 for c in calls if c[0] == what and c[1] == "begin")


def states(log):
    return [int(s) for s in re.findall(r"D usb-disk: screen: state (\d+)", log)]


def spinners(log):
    """the states shown with a spinner in sight"""
    return {int(s) for s, sp in re.findall(r"D usb-disk: screen: state (\d+)[^\n]*?(, a spinner)?\n", log) if sp}


# enum usb_disk_state (gui/ctx.h)
OFF, STARTING, NO_HOST, SHARED, STOPPING, EJECTED, BUSY, FAILED, GIVEN_BACK, STUCK = range(10)
SCREEN_HOME, SCREEN_USB_DISK = 0, 7


def where(log):
    w = re.findall(r"I where: screen (\d+), focus (\S+) \"(.*)\"", log)
    return (int(w[-1][0]), w[-1][1], w[-1][2]) if w else (None, None, None)


def burst():
    words = ["wait:%d %s" % (250, k) for k in "babababa"]
    log, calls, _ = run("burst", [OPEN, ("sleep", 0.8), "vol+ wait:200 " + " ".join(words) + " a:2000",
                                  ("sleep", 6.5)], {"FAKE_USB_START_S": "5"})
    # control is not held by the command: the volume key's level comes at once
    shared = log.find("games partition shared")
    level = log.find("I note: level")
    expect("burst: control answers meanwhile (the volume key's level before it is given)", 0 <= level < shared,
           "level at %d, given at %d" % (level, shared))
    expect("burst: one start", count(calls, "start") == 1, str(calls))
    expect("burst: nothing taken back", count(calls, "stop") == 0, str(calls))
    expect("burst: the presses meanwhile dropped", len(re.findall(r"usb-disk: [ab] dropped", log)) >= 8,
           str(re.findall(r"usb-disk: .* dropped.*", log)))
    expect("burst: with the computer, the screen there", states(log)[-1:] == [SHARED] and
           where(log)[0] == SCREEN_USB_DISK, "%s %s" % (states(log), where(log)))
    expect("burst: a spinner said it worked (giving shown first)", STARTING in states(log) or OFF in states(log),
           str(states(log)))


def b_twice():
    # the last A, on home, checks where the focus is: it opens the USB disk again
    log, calls, games = run("b-twice", [OPEN, ("sleep", 3.5), "b", ("sleep", 0.4), "b",
                                        ("sleep", 1.0), "b", ("sleep", 0.2), "b b a", ("sleep", 3.0),
                                        "a", ("sleep", 0.6)])
    kinds = [c[0] for c in calls if c[1] == "begin" and c[0] != "status"]
    expect("b-twice: one start, one stop (then A on home: one start)", kinds == ["start", "stop", "start"],
           str(kinds))
    presses = [m.start() for m in re.finditer(r"D script: press b", log)]
    given = log.find("D control: action usb-disk 0")
    expect("b-twice: given back by the third B (a second after the first), not the second",
           len(presses) >= 3 and presses[2] < given and (len(presses) < 4 or given < presses[3]), str(given))
    expect("b-twice: asked to eject first", log.count("Eject the disk on the computer first") == 1,
           str(re.findall(r"note: .*", log)))
    back = log.split("the games partition is back")
    expect("b-twice: the screen closed itself once it was back", len(back) == 2 and GIVEN_BACK in states(log) and
           re.search(r"D nav: screen 0, depth 1", back[1]), str(states(log)))
    built = re.findall(r"D home: home built: (\d+) games", back[-1])
    expect("b-twice: home with its games again", built and built[0] == "2", str(built))
    # the focus where it was: A there opens the USB disk again
    expect("b-twice: the focus on the USB disk's round button (A opens it again)",
           back[-1].count("sharing the games partition") == 1, back[-1][-400:])
    expect("b-twice: the presses while taking it back did nothing",
           re.search(r"[ab] dropped", log.split("I usb-disk: taking the games partition back")[1]) is not None,
           "none dropped")


def fifo_burst():
    """presses quicker than control answers (written at once into the FIFO): the one
    posted is answered before any other counts"""
    taps = lambda b, n: [l for _ in range(n) for l in ("press " + b, "release " + b)]
    log, calls, _ = run("fifo-burst", [OPEN, ("sleep", 3.5), "b", ("sleep", 1.3), ("fifo", taps("b", 4)),
                                       ("sleep", 2.0)])
    expect("fifo-burst: B four times at once: one action, one stop",
           log.count("D control: action usb-disk 0") == 1 and count(calls, "stop") == 1,
           "%d actions %s" % (log.count("D control: action usb-disk 0"), calls))
    log, calls, _ = run("fifo-burst-a", [OPEN, ("sleep", 3.5), ("touch", "eject"), ("sleep", 3.0),
                                         ("fifo", taps("a", 4)), ("sleep", 3.5)])
    expect("fifo-burst: A four times at once after an eject: one action, one start",
           log.count("D control: action usb-disk 1") == 1 and count(calls, "start") == 2,
           "%d actions %s" % (log.count("D control: action usb-disk 1"), calls))


def b_late():
    log, calls, _ = run("b-late", [OPEN, ("sleep", 3.5), "b", ("sleep", 3.4), "b", ("sleep", 1.0)])
    expect("b-late: asked again, not taken back", log.count("Eject the disk on the computer first") == 2 and
           count(calls, "stop") == 0, "%s %s" % (calls, re.findall(r"note: .*", log)))


def no_host():
    log, calls, _ = run("no-host", [("touch", "nohost"), OPEN, ("sleep", 3.5), "b", ("sleep", 2.5)])
    expect("no-host: said so", NO_HOST in states(log), str(states(log)))
    expect("no-host: B takes it back at once, the screen goes", count(calls, "stop") == 1 and
           "Eject the disk" not in log and where(log)[0] == SCREEN_HOME, "%s %s" % (calls, where(log)))


def busy():
    log, calls, _ = run("busy", [("touch", "busy"), OPEN, ("sleep", 4.5), ("rm", "busy"), "a",
                                 ("sleep", 3.5)])
    starts = [c for c in calls if c[0] == "start" and c[1] == "end"]
    expect("busy: tried again a while, then said so", len(starts) == 11 and BUSY in states(log) and
           all(c[2] == "2" for c in starts[:10]), "%s %s" % (starts, states(log)))
    expect("busy: A with the card free gives it", states(log)[-1:] == [SHARED] and starts[-1][2] == "0" and
           count(calls, "stop") == 0, "%s %s" % (states(log), calls[-3:]))


def eject():
    log, calls, _ = run("eject", [OPEN, ("sleep", 3.5), ("touch", "eject"), ("sleep", 3.0),
                                  "b", ("sleep", 1.0)])
    expect("eject: taken back by itself, said so", count(calls, "stop") == 1 and EJECTED in states(log),
           "%s %s" % (calls, states(log)))
    # B while it is being taken back (not asked by the screen: the
    # computer ejected it): dropped, the screen stays and says it is back
    log2, calls2, _ = run("eject-b", [OPEN, ("sleep", 3.5), ("touch", "eject"), ("sleep", 1.6), "b",
                                      ("sleep", 3.0)], {"FAKE_USB_STOP_S": "2.5"})
    during = log2.split("I usb-disk: ejected by the computer")[-1].split("the games partition is back")[0]
    expect("eject: B while taken back dropped, the screen there after", "b dropped: a command runs" in during and
           states(log2)[-1:] == [EJECTED] and where(log2)[0] == SCREEN_USB_DISK,
           "%s %s" % (states(log2), where(log2)))
    expect("eject: B goes, no second stop", count(calls, "stop") == 1 and where(log)[0] == SCREEN_HOME,
           "%s %s" % (calls, where(log)))


def back():
    log, calls, games = run("back", [OPEN, ("sleep", 0.8), ("ctl", "back", 0.1), ("sleep", 6.0)])
    expect("back: given, then taken back, once each", count(calls, "start") == 1 and count(calls, "stop") == 1,
           str(calls))
    expect("back: home said the card was away", "home: the games card is" in log,
           str(re.findall(r"home: .*", log)))
    built = re.findall(r"D home: home built: (\d+) games", log.split("the games partition is back")[-1])
    expect("back: home shows the games again", built and built[-1] == "2", str(built))


def texts():
    """every state's words whole (BARE_APP_UI_CHECK: nothing cut) on both grids, both languages"""
    for pf in ("pc-mem", "pc-wide"):
        for lang in ("en", "ru"):
            tag = "texts-%s-%s" % (pf, lang)
            log, calls, _ = run(tag, [("touch", "nohost"), OPEN, ("sleep", 3.2), ("rm", "nohost"), ("sleep", 1.5),
                                      "b", ("sleep", 0.5), ("touch", "eject"), ("sleep", 2.5), ("touch", "busy"),
                                      "a", ("sleep", 4.5)], {"FAKE_USB_STOP_S": "1.5"}, pf=pf, lang=lang)
            seen = set(states(log))
            expect("%s: giving and taking back with a spinner in sight, nothing else" % tag,
                   spinners(log) == {STARTING, STOPPING} or spinners(log) == {OFF, STARTING, STOPPING},
                   str(sorted(spinners(log))))
            expect("%s: each state shown, nothing cut" % tag,
                   {STARTING, NO_HOST, SHARED, STOPPING, EJECTED, BUSY} <= seen and "ui-check: screen" not in
                   re.sub(r"ui-check: screen \d+: \d+ lists.*", "", log), str(sorted(seen)))


def unavailable():
    log, calls, _ = run("unavailable", [OPEN, ("sleep", 1.0), "a", ("sleep", 0.3), "b", ("sleep", 1.0)],
                        cmd=False)
    expect("unavailable: nothing run, B goes", not calls and where(log)[0] == SCREEN_HOME,
           "%s %s" % (calls, where(log)))


def stop_fail():
    """the command could not take the card back (the SDK's exits 1 when it
    cannot mount /games again): not said as back, the screen says what
    happened and stays; home shows the card did not come back; A tries
    again (it works now): back, the screen goes, home has its games"""
    log, calls, _ = run("stop-fail", [OPEN, ("sleep", 3.5), ("touch", "stop-fail"), "b", ("sleep", 1.4), "b",
                                      ("sleep", 3.0), ("ctl", "where", 0.5), ("rm", "stop-fail"), "a",
                                      ("sleep", 4.0)])
    first = log.split("I usb-disk: taking the games partition back")
    stuck_part = log.split("D control: action usb-disk 0")
    expect("stop fails: not said as back", len(first) > 1 and "the games partition is back" not in
           (stuck_part[1] if len(stuck_part) > 2 else ""), str(states(log)))
    expect("stop fails: the state says it did not come back, the screen stays",
           STUCK in states(log) and states(log).index(STUCK) < states(log).index(GIVEN_BACK) if
           GIVEN_BACK in states(log) else STUCK in states(log), str(states(log)))
    w = re.findall(r"I where: screen (\d+)", log)
    expect("stop fails: the screen there while it is not back", len(w) >= 1 and w[0] == str(SCREEN_USB_DISK), str(w))
    expect("stop fails: A tries again: a second stop, then back", count(calls, "stop") == 2 and
           "the games partition is back" in log and GIVEN_BACK in states(log), str(calls))
    built = re.findall(r"D home: home built: (\d+) games", log)
    expect("stop fails: home with its games once back", built and built[-1] == "2", str(built))


def stop_kinds():
    """each way a stop can fail is seen: exit 1 with the card no longer
    shared (the SDK's when /games is not mounted again: only the exit code
    says it), exit 0 with it still shared (only status says it)"""
    for knob in ("stop-unmounted", "stop-lies"):
        log, calls, _ = run(knob, [OPEN, ("sleep", 3.5), ("touch", knob), "b", ("sleep", 1.4), "b", ("sleep", 3.0),
                                   ("rm", knob)])
        expect("%s: not back, said so" % knob, STUCK in states(log) and "the games partition is back" not in log,
               str(states(log)))


def stop_fail_home():
    """not back, the screen left: home says the card did not come back (not
    an empty row); quitting tries once more (the games back: the harness
    checks)"""
    log, calls, _ = run("stop-fail-home", [OPEN, ("sleep", 3.5), ("touch", "stop-fail"), "b", ("sleep", 1.4), "b",
                                           ("sleep", 3.0), "b", ("sleep", 1.5), ("rm", "stop-fail")])
    expect("not back, home: the frame says so", "the games card is not back from the computer" in log,
           re.findall(r"home: the games card.*", log))
    expect("not back, home: no stop by itself after the failed one", count(calls, "stop") == 1, str(calls))
    expect("not back, quitting: taken back then", "quitting: taking the games partition back" in log, "no stop")


def stuck_open():
    """a stop failed, the screen left; the disk opened again (home's frame,
    A: the screen asked for): it says the card is not back and offers it
    again, nothing shared anew (round 2's review of run 2: it showed "with
    the computer" and "B Disconnect"); A then takes it back"""
    log, calls, _ = run("stuck-open", [OPEN, ("sleep", 3.5), ("touch", "stop-fail"), "b", ("sleep", 1.4), "b",
                                       ("sleep", 3.0), "b", ("sleep", 1.5), ("ctl", "open usb-disk", 1.5),
                                       ("ctl", "where", 0.5),
                                       ("rm", "stop-fail"), "a", ("sleep", 4.0)])
    after = log.split("D control: action open-screen 7")[-1]
    opened = [int(s) for s in re.findall(r"D usb-disk: screen: state (\d+)", after)]
    w = re.findall(r"I where: screen (\d+)", after)
    expect("stuck, opened again: the screen opened", w[:1] == [str(SCREEN_USB_DISK)] and
           log.count("action open-screen 7") == 2, str(w))
    expect("stuck, opened again: not shared anew", count(calls, "start") == 1, str(calls))
    expect("stuck, opened again: the screen says not back", opened[:1] == [STUCK], str(opened[:4]))
    expect("stuck, opened again: A takes it back", count(calls, "stop") == 2 and "the games partition is back" in log,
           str(calls))


def stop_hang_quit():
    """quitting while a stop hangs: bare_app waits for it 15 s at most, says
    so, and ends (round 2's review of run 2: it waited for ever)"""
    t = time.time()
    log, calls, _ = run("stop-hang", [OPEN, ("sleep", 3.5), ("touch", "stop-hang"), "b", ("sleep", 2.0)],
                        quit_s=40, hung=True)	# the stop never ended: the games not back (said)
    took = time.time() - t
    expect("stop hangs, quitting: not waited for more than 15 s", "has not ended in 15 s" in log and "bye" in log and
           took < 3.5 + 2.0 + 1.0 + 25, "%.0f s, %s" % (took, re.findall(r"usb-disk: quitting.*", log)))


def restart():
    """a bare_app killed with the card at the computer; the next one asks
    status: no computer holds it -> taken back at once; the computer holds
    it -> shown as shared (home's frame), nothing taken"""
    run("restart", [OPEN, ("sleep", 3.5)], kill=True)
    log, calls, games = run("restart", [("sleep", 3.0)], again=True)
    expect("restart, the computer holds it: asked, not taken back", count(calls, "status") >= 1 and
           count(calls, "stop") == 0 and "with the computer (left so before)" in log, str(calls))
    expect("restart, the computer holds it: home says so", "home: the games card is with the computer" in log,
           re.findall(r"home: .*", log)[:3])
    run("restart-free", [OPEN, ("sleep", 3.5)], kill=True)
    open(os.path.join(WORK, "restart-free", "usb", "nohost"), "w").close()
    log, calls, games = run("restart-free", [("sleep", 3.0)], again=True)
    expect("restart, no computer holds it: taken back at the start", count(calls, "stop") == 1 and
           "taken back" in log and os.path.isdir(games), str(calls))
    built = re.findall(r"D home: home built: (\d+) games", log)
    expect("restart, no computer holds it: home with its games", built and built[-1] == "2", str(built))


def sleep_held():
    """the card at the computer: the power key darkens the screen, the
    device does not sleep (BARE_APP_SUSPEND: /bin/true); without it, it
    sleeps (the pair); auto sleep does not come while the card is away"""
    env = {"BARE_APP_SUSPEND": "/bin/true"}
    log, _, _ = run("sleep-free", [("sleep", 1.0), ("ctl", "press power", 0.1), ("ctl", "release power", 13.0),
                                   ("ctl", "press power", 0.1), ("ctl", "release power", 1.0)], env)
    expect("sleep: the card here: the device sleeps", "going to sleep" in log, "no sleep")
    log, _, _ = run("sleep-held", [OPEN, ("sleep", 3.5), ("ctl", "press power", 0.1), ("ctl", "release power", 14.0),
                                   ("ctl", "press power", 0.1), ("ctl", "release power", 1.0)], env)
    expect("sleep: the card at the computer: no sleep", "going to sleep" not in log and
           "no sleep: the games card is with the computer" in log, re.findall(r"view: .*sleep.*", log)[:3])
    # held 80 s, then given back (B): the minute counted again from then,
    # not asleep seconds after (round 2's review of run 2)
    log, _, _ = run("auto-sleep-held", [OPEN, ("sleep", 80.0), ("ctl", "back", 0.5), ("sleep", 8.0)], env,
                    conf="auto_sleep=1\n")
    expect("auto sleep: not while the card is at the computer", "auto sleep after" not in log.split(
        "the games partition is back")[0] and "going to sleep" not in log.split("the games partition is back")[0],
        re.findall(r"view: auto sleep.*", log))
    expect("auto sleep: not right after the card came back (the minute anew)", "the games partition is back" in log
           and "auto sleep after" not in log, re.findall(r"view: auto sleep.*|usb-disk: the games partition is back", log))


def launch():
    """a game asked for (the FIFO's launch) while the card is with the
    computer: not started, said why"""
    log, _, _ = run("launch", [OPEN, ("sleep", 3.5), ("ctl", "launch Game One", 2.0)])
    expect("launch while away: not started", "not started: the games card is with the computer" in log and
           "game: started" not in log, re.findall(r"W view: .*not started.*", log))


ALL = {"stuck-open": stuck_open, "stop-hang": stop_hang_quit, "launch": launch, "stop-fail": stop_fail, "stop-kinds": stop_kinds, "stop-fail-home": stop_fail_home, "restart": restart, "sleep": sleep_held,
       "burst": burst, "b-twice": b_twice, "fifo-burst": fifo_burst, "b-late": b_late, "no-host": no_host, "busy": busy,
       "eject": eject, "back": back, "texts": texts, "unavailable": unavailable}
for name in CASES or ALL:
    ALL[name]()
if failures:
    print("\n%d failed:\n  %s" % (len(failures), "\n  ".join(failures)))
    sys.exit(1)
print("all passed")
