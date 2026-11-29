#!/usr/bin/env python3
"""
A row shows an entity, and what is done is done to that entity (B-2's
review 1): a network (its name and security), a Bluetooth device (its
address), a file (its name in its directory), an entry of the install
folder or an update file (its path). Each case makes the entity leave the
row between the press and what it does, and checks that nothing is done to
the one now in its place:

  wifi-forget   X on a saved network, it goes out of range, X again: the
                neighbour now in its row is not forgotten ("X again" taken
                back); X twice with nothing changed forgets it
  wifi-a        A held on a network while it goes: let go, nothing joined;
                held on the only network while it goes (the focus falls on
                the switch): let go, Wi-Fi not switched off
  wifi-move     30 networks changing all the time, 60 presses of A (40 to
                900 ms) on one that never goes itself: each joins it, also
                when its row moved while A was held (the recheck of B-2's
                review: A let go on the row in focus showing the same
                network, wherever that row is)
  bt-forget     the same for a paired device
  bt-a          A held on a device while it goes: nothing done; on the only
                one: Bluetooth not switched off
  bt-move       wifi-move's for 30 devices: each press connects or
                disconnects that one
  bt-pin        the pairing question (the one dialog, its own footer, No
                in focus) is about its device: the device gone, the
                question goes, answered No; Yes on it pairs (B-2's review 12)
  files-menu    the menu opened on a file, the file replaced under it by
                another: Delete deletes no other file
  files-rename  a file's new name typed while the file is renamed away:
                its rename fails, the keyboard stays with the name and the
                error under the field, F1 again renames nothing else
                (B-2's review 9: a name "a/b", a name there already: the
                keyboard stays with what was typed, the error under it)
  install       a scan of the install folder comes while the question is up
                (or after Yes): the entry in its place is not installed; it
                comes while A is held on an entry: the question is about
                that entry where its row went (C, B: B), or none if it is
                gone (A)
  update        the update files' scan comes while the question is up (or
                after Yes): another file is not installed; while A is held:
                the question is about that file where its row went, or none
  update-order  the files by build number, newest first (1000 above 478),
                those older than the installed build under "Older than the
                installed one", those without a number (or with no number
                in BUILD=) last under theirs, by version; the running one
                not shown; of 11 files the 8 newest (not the first 8 read);
                the question and what was installed say the build number
  info          the box of one button (an installer this device does not
                unpack: ui_info()): its footer says B too ("B Close, A OK"),
                B closes it as A does
  wifi-key      a key of 7 characters refused (the keyboard stays), 8, 63
                taken, 64 typed: 63 taken (the field's limit)
  kb-notes      a message while a keyboard is open waits until it closes, the
                volume shows at once (B-2's review 7)
  captions      a group's caption only over its rows, the spinner at the
                switch while none is available (B-2's review 11)

usage: ui_rows.py BARE_APP FAKE_GAME WORKDIR [case...]
"""
import os
import re
import shutil
import signal
import stat
import subprocess
import sys
import time

import uicheck

BARE_APP, FAKE, WORK = sys.argv[1:4]
CASES = sys.argv[4:]
PF = "pc-mem"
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


def run(tag, steps, env_extra=None, home_files=None, lang="en"):
    """steps: script words, ("ctl", line[, s]), ("sleep", s), ("raw", words: not
    waited for), ("touch", path), ("rm", path), ("call", fn); the log, HOME's files"""
    work = os.path.join(WORK, tag)
    shutil.rmtree(work, ignore_errors=True)
    home = os.path.join(work, "home")
    os.makedirs(home)
    for name, data in (home_files or {}).items():
        with open(os.path.join(home, name), "wb") as f:
            f.write(data)
    env = dict(os.environ)
    env.update({"HOME": home, "BARE_APP_CONFIG": os.path.join(work, "conf"),
                "BARE_APP_CTL": os.path.join(work, "ctl"), "BARE_APP_NATIVE_DIRS": os.path.join(work, "games"),
                "BARE_APP_NATIVE_DATA": os.path.join(work, "data"), "BARE_APP_WINE_GAMES": os.path.join(work, "none"),
                "BARE_APP_RUN": os.path.join(work, "run"), "BARE_APP_LANG": lang})
    env.update(uicheck.ENV)
    env.update(env_extra or {})
    env.pop("BARE_APP_SHOT", None)
    logpath = os.path.join(work, "log")
    with open(logpath, "w") as log:
        p = subprocess.Popen([BARE_APP, "--platform", PF, "-v"], stdin=subprocess.PIPE, stdout=log, stderr=log,
                             env=env)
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
                    time.sleep(st[2] if len(st) > 2 else 0.8)
                elif st[0] == "sleep":
                    time.sleep(st[1])
                elif st[0] == "raw":
                    p.stdin.write((st[1] + "\n").encode())
                    p.stdin.flush()
                elif st[0] == "touch":
                    open(st[1], "w").close()
                elif st[0] == "rm":
                    os.unlink(st[1])
                elif st[0] == "call":
                    st[1]()
                elif st[0] == "seek":
                    # down until the focus is on the row named (the order of a
                    # group is the list's own): the log says where it is
                    for _ in range(st[2] if len(st) > 2 else 12):
                        with open(logpath, errors="replace") as f:
                            at = re.findall(r"\] D focus: \d+/\d+ (.*)", f.read())
                        if at and at[-1].startswith(st[1]):
                            break
                        p.stdin.write(b"down wait:250\n")
                        p.stdin.flush()
                        time.sleep(0.5)
            else:
                p.stdin.write((st + "\n").encode())
                p.stdin.flush()
                time.sleep(script_ms(st) / 1000 + 0.05)
        time.sleep(0.5)
        p.send_signal(signal.SIGTERM)
        try:
            p.wait(10)
        except subprocess.TimeoutExpired:
            p.kill()
    files = sorted(os.listdir(home))
    with open(logpath, errors="replace") as f:
        log = f.read()
    uicheck.verify(tag, log, failures)
    return log, files


def expect(name, cond, why=""):
    print("%-72s %s" % (name, "ok" if cond else "FAIL: " + why), flush=True)
    if not cond:
        failures.append("%s: %s" % (name, why))


def focus_to(text, n):
    return " ".join(["down wait:200"] * n)


# ---- Wi-Fi ---------------------------------------------------------------------

def wifi_env(work_tag):
    drop = os.path.join(WORK, work_tag + ".drop")
    if os.path.exists(drop):
        os.unlink(drop)
    return drop, {"BARE_APP_SIM_WIFI_NETS": "4", "BARE_APP_SIM_WIFI_SAVED": "Network 02,Network 04",
                  "BARE_APP_SIM_WIFI_DROP": "Network 02", "BARE_APP_SIM_WIFI_DROP_FILE": drop}


def wifi_forget():
    # rows: the switch, Network 01 (connected), Network 02, 04 (saved), 03
    drop, env = wifi_env("wf")
    log, _ = run("wifi-forget", [("ctl", "open wifi", 1.5), ("seek", "Network 02"), "x wait:200",
                                 ("touch", drop), ("sleep", 1.8), "x wait:300", ("sleep", 0.5)], env)
    focus = re.findall(r"\] D focus: \d+/\d+ (.*)", log)
    expect("wifi-forget: X was on Network 02", "Network 02" in focus, str(focus[-3:]))
    expect("wifi-forget: its neighbour not forgotten", 'forget "' not in log,
           str(re.findall(r'I wifi: forget ".*"', log)))
    # taken back when the row changed, not only when X came again
    xs = [m.start() for m in re.finditer(r"D script: press x", log)]
    back = log.find("forget Network 02: asked no more")
    expect("wifi-forget: \"X again\" taken back as the row changed", len(xs) == 2 and 0 < back < xs[1] and
           "note: taken back: X again" in log, "not taken back before the second X")
    os.unlink(drop)
    log, _ = run("wifi-forget2", [("ctl", "open wifi", 1.5), ("seek", "Network 02"), "x wait:200",
                                  "x wait:500"], env)
    expect("wifi-forget: X twice forgets it", 'I wifi: forget "Network 02"' in log, "not forgotten")


def wifi_a():
    drop, env = wifi_env("wa")
    log, _ = run("wifi-a", [("ctl", "open wifi", 1.5), ("seek", "Network 02"), ("raw", "a:2000"),
                            ("sleep", 0.4), ("touch", drop), ("sleep", 2.6)], env)
    expect("wifi-a: A let go on a row now showing another: nothing joined", "connect to" not in log and
           re.search(r'A pressed on "Network 02" \(secured\), let go on "Network \d+".*: nothing done', log),
           str(re.findall(r"connect to.*|A pressed on .*", log)))
    os.unlink(drop)
    log, _ = run("wifi-a2", [("ctl", "open wifi", 1.5), ("seek", "Network 02"), "a wait:800"], env)
    expect("wifi-a: A on it joins it", 'connect to "Network 02"' in log, "not joined")
    # the only network goes under a held A: the focus falls on the switch,
    # A let go there switches nothing
    drop = os.path.join(WORK, "wa1.drop")
    if os.path.exists(drop):
        os.unlink(drop)
    log, _ = run("wifi-a-switch", [("ctl", "open wifi", 1.5), ("seek", "Network 01"), ("raw", "a:2000"),
                                   ("sleep", 0.4), ("touch", drop), ("sleep", 2.6)],
                 {"BARE_APP_SIM_WIFI_NETS": "1", "BARE_APP_SIM_WIFI_DROP": "Network 01",
                  "BARE_APP_SIM_WIFI_DROP_FILE": drop})
    expect("wifi-a: the only network gone under A: let go on the switch, nothing switched",
           "action wifi-enable" not in log and 'let go on the switch: nothing done' in log,
           str(re.findall(r"action wifi-enable.*|A pressed on .*", log)))
    os.unlink(drop)


# 60 presses: as many short (40..200 ms) as long (500..900 ms), the lengths
# of the reviewer's measure
PRESSES = [40, 80, 120, 160, 200, 500, 600, 700, 800, 900] * 6


def moves(log, tag, key):
    return log.count("D %s: A on %s: its row moved while held, done" % (tag, key))


def wifi_move():
    # Network 15 (open: joined without a key; never out of range, never
    # joined: the simulator's wrong key) last of those available, under
    # networks that come and go: its row moves
    env = {"BARE_APP_SIM_WIFI_NETS": "30", "BARE_APP_SIM_WIFI_CHURN": "1",
           "BARE_APP_SIM_WIFI_SAVED": "Network 04,Network 08", "BARE_APP_SIM_WIFI_STAY": "Network 15"}
    steps = [("ctl", "open wifi", 1.5), ("seek", "Network 15", 24)]
    steps += ["a:%d wait:1500" % ms for ms in PRESSES]
    log, _ = run("wifi-move", steps, env)
    joins = re.findall(r'I wifi: connect to "(.*?)"', log)
    moved = moves(log, "wifi", '"Network 15"')
    print("wifi-move: %d presses, %d joins, the row moved under %d of them" % (len(PRESSES), len(joins), moved))
    expect("wifi-move: every press joins the network pressed on (%d of %d)" % (len(joins), len(PRESSES)),
           len(joins) == len(PRESSES) and set(joins) == {"Network 15"}, str(joins[:8]) + " ...")
    expect("wifi-move: none refused", "nothing done" not in log, str(re.findall(r"A pressed on .*|A let go .*", log)))
    expect("wifi-move: its row moved under some of them (else the case is not tested)", moved >= 3, str(moved))


# ---- Bluetooth -------------------------------------------------------------------

def bt_env(tag, addr):
    drop = os.path.join(WORK, tag + ".drop")
    if os.path.exists(drop):
        os.unlink(drop)
    return drop, {"BARE_APP_SIM_BT_DROP": addr, "BARE_APP_SIM_BT_DROP_FILE": drop}


XBOX = "E4:17:D8:00:00:01"	# Xbox Wireless Controller, connected
WH = "38:18:4C:00:00:02"	# WH-1000XM4, paired
PIXEL = "B8:7B:C5:00:00:05"	# Pixel 7: asks to compare a code


def bt_forget():
    # rows: the switch, Xbox (connected), WH-1000XM4 (paired), the ones nearby
    drop, env = bt_env("bf", WH)
    log, _ = run("bt-forget", [("ctl", "open bluetooth", 1.5), ("seek", "WH-1000XM4"), "x wait:200",
                               ("touch", drop), ("sleep", 1.0), "x wait:300", ("sleep", 0.3)], env)
    expect("bt-forget: the neighbour not forgotten", "I bt: forget" not in log,
           str(re.findall(r"I bt: forget.*", log)))
    xs = [m.start() for m in re.finditer(r"D script: press x", log)]
    back = log.find("forget %s: asked no more" % WH)
    expect("bt-forget: \"X again\" taken back as the row changed", len(xs) == 2 and 0 < back < xs[1],
           "not taken back before the second X")
    os.unlink(drop)
    log, _ = run("bt-forget2", [("ctl", "open bluetooth", 1.5), ("seek", "WH-1000XM4"), "x wait:200",
                                "x wait:400"], env)
    expect("bt-forget: X twice forgets it", "I bt: forget %s" % WH in log, "not forgotten")


def bt_a():
    drop, env = bt_env("ba", WH)
    log, _ = run("bt-a", [("ctl", "open bluetooth", 1.5), ("seek", "WH-1000XM4"), ("raw", "a:2000"),
                          ("sleep", 0.4), ("touch", drop), ("sleep", 2.6)], env)
    expect("bt-a: A let go on a row now showing another: nothing done",
           not re.search(r"I bt: (connect|disconnect|pair) ", log) and
           "A pressed on %s, let go on " % WH in log, str(re.findall(r"I bt: (?:dis)?connect.*|A pressed on .*", log)))
    os.unlink(drop)
    log, _ = run("bt-a2", [("ctl", "open bluetooth", 1.5), ("seek", "WH-1000XM4"), "a wait:800"], env)
    expect("bt-a: A on it connects it", "I bt: connect %s" % WH in log, "not connected")
    # the only device goes: the focus falls on the switch
    drop, env = bt_env("ba1", XBOX)
    env["BARE_APP_SIM_BT_DEVS"] = "1"
    log, _ = run("bt-a-switch", [("ctl", "open bluetooth", 1.5), ("seek", "Xbox"), ("raw", "a:2000"),
                                 ("sleep", 0.4), ("touch", drop), ("sleep", 2.6)], env)
    expect("bt-a: the only device gone under A: let go on the switch, nothing switched",
           "action bt-enable" not in log and "let go on the switch: nothing done" in log and
           not re.search(r"I bt: (connect|disconnect|pair) ", log),
           str(re.findall(r"action bt-enable.*|A pressed on .*", log)))
    os.unlink(drop)


MOVER = "02:00:00:00:00:1C"	# Device 28, paired, made-up: under other paired ones


def bt_move():
    env = {"BARE_APP_SIM_BT_DEVS": "30", "BARE_APP_SIM_BT_CHURN": "1", "BARE_APP_SIM_BT_STAY": MOVER}
    steps = [("ctl", "open bluetooth", 1.5), ("seek", "Device 28", 20)]
    steps += ["a:%d wait:1400" % ms for ms in PRESSES]
    log, _ = run("bt-move", steps, env)
    done = re.findall(r"I bt: (connect|disconnect|pair) (\S+)", log)
    moved = moves(log, "bt", MOVER)
    print("bt-move: %d presses, %d done, the row moved under %d of them" % (len(PRESSES), len(done), moved))
    expect("bt-move: every press connects or disconnects the device pressed on (%d of %d)" %
           (len(done), len(PRESSES)), len(done) == len(PRESSES) and {a for _, a in done} == {MOVER} and
           all(d == ("connect" if i % 2 == 0 else "disconnect") for i, (d, _) in enumerate(done)),
           str(done[:6]) + " ...")
    expect("bt-move: none refused", "nothing done" not in log, str(re.findall(r"A pressed on .*|A let go .*", log)))
    expect("bt-move: its row moved under some of them (else the case is not tested)", moved >= 3, str(moved))


def bt_pin():
    drop, env = bt_env("bp", PIXEL)
    # Pixel 7 the 6th row: the switch, Xbox, WH, Keyboard, 8BitDo, Pixel
    steps = [("ctl", "open bluetooth", 2.0), ("seek", "Pixel 7"), "a wait:2000"]
    log, _ = run("bt-pin", steps + [("touch", drop), ("sleep", 1.0)], env)
    expect("bt-pin: the question asked in the dialog", re.search(r"D dialog: .*Pixel 7.* / Yes", log),
           "no dialog")
    expect("bt-pin: its own footer, No in focus", "D footer: B No | A OK" in log,
           str(re.findall(r"D footer: .*", log)[-3:]))
    expect("bt-pin: the device gone, the question goes, answered No",
           "the question about %s goes: answered No" % PIXEL in log and "D dialog: taken away" in log,
           "still asked")
    expect("bt-pin: nothing paired", "Paired" not in "".join(re.findall(r"note: message: (.*)", log)), "paired")
    os.unlink(drop)
    log, _ = run("bt-pin2", steps + ["down wait:200", "a wait:2500"], env)
    expect("bt-pin: Yes pairs it", any("Paired" in m and "Pixel 7" in m
                                       for m in re.findall(r"note: message: (.*)", log)), "not paired")


# ---- files --------------------------------------------------------------------------

FILES = {"a.txt": b"a\n", "b.txt": b"b\n", "c.txt": b"c\n"}


def files_menu():
    def swap():
        home = os.path.join(WORK, "files-menu", "home")
        os.unlink(os.path.join(home, "b.txt"))
        with open(os.path.join(home, "b0.txt"), "w") as f:
            f.write("other\n")
    # rows: "..", a.txt, b.txt, c.txt; the menu: Edit, Rename, Delete...
    log, files = run("files-menu", [("ctl", "open files", 1.0), "down wait:150 down wait:150", "x wait:400",
                                    ("call", swap), ("sleep", 2.6),
                                    "down wait:150 down wait:150 a wait:500", "a wait:1200"], home_files=FILES)
    expect("files-menu: the file asked about not another one deleted", "b0.txt" in files and "a.txt" in files and
           "c.txt" in files, str(files))


def files_rename():
    def away():
        home = os.path.join(WORK, "files-rename", "home")
        os.rename(os.path.join(home, "b.txt"), os.path.join(home, "b2.txt"))
    t = Typist(PF)
    log, files = run("files-rename", [("ctl", "open files", 1.0), "down wait:150 down wait:150", "x wait:400",
                                      "down wait:150 a wait:700", ("call", away), ("sleep", 2.5), t.type("x"),
                                      "f1 wait:1200", "f1 wait:1200"], home_files=FILES)
    expect("files-rename: the file gone: nothing else renamed", "b2.txt" in files and "b.txtx" not in files and
           "b2.txtx" not in files, str(files))
    expect("files-rename: the keyboard stays, the error under the field", "kb: refused: b.txt" in log and
           "D kb: cancel" not in log, str(re.findall(r"kb: refused.*", log)))
    t = Typist(PF)
    log, files = run("files-names", [("ctl", "open files", 1.0), "down wait:150 down wait:150", "x wait:400",
                                     "down wait:150 a wait:700", "x wait:100 " * 5, t.type("a.txt"), "f1 wait:1200",
                                     "x wait:100 " * 5, t.type("a/b"), "f1 wait:600", "x wait:100 " * 3,
                                     t.type("d.txt"), "f1 wait:1200"], home_files=FILES)
    refused = re.findall(r"kb: refused: (.*)", log)
    expect("files-names: there already: refused under the field", any("a.txt" in r for r in refused), str(refused))
    expect("files-names: \"a/b\": refused under the field", any("a/b" in r for r in refused), str(refused))
    expect("files-names: the keyboard kept the name: then renamed", "d.txt" in files and "b.txt" not in files,
           str(files))


# ---- install, update ------------------------------------------------------------------

FAKE_INSTALL = r"""#!/bin/sh
# a fake game-install: the second scan and later slow, with another list
n=$(cat "$0.n" 2>/dev/null || echo 0)
case "$1" in
scan)
	echo $((n + 1)) > "$0.n"
	if [ "$n" -ge 1 ]; then
		sleep 1.5
		printf 'entry\t/i/C\tfolder\tc\tGame C\t-\tnew\nentry\t/i/B\tfolder\tb\tGame B\t-\tnew\n'
	else
		printf 'entry\t/i/A\tfolder\ta\tGame A\t-\tnew\nentry\t/i/B\tfolder\tb\tGame B\t-\tnew\n'
	fi;;
install|remove) echo "$*" >> "$0.calls"; echo "done x";;
esac
exit 0
"""


def install():
    for case, after in (("install", [("sleep", 3.0)]), ("install-yes", ["down wait:150", "a wait:3000"])):
        d = os.path.join(WORK, case + "-bin")
        shutil.rmtree(d, ignore_errors=True)
        os.makedirs(d)
        gi = os.path.join(d, "game-install")
        with open(gi, "w") as f:
            f.write(FAKE_INSTALL)
        os.chmod(gi, 0o755)
        log, _ = run(case, [("ctl", "open install", 1.5), "y wait:100", "a wait:400"] + after,
                     {"BARE_APP_GAME_INSTALL": gi})
        calls = open(gi + ".calls").read() if os.path.exists(gi + ".calls") else ""
        expect("%s: the list changed: nothing installed" % case, not calls, calls.strip())
        if case == "install":
            expect("install: the question taken away", "the question's entry is gone" in log and
                   "D dialog: taken away" in log, "still asked")
        else:
            expect("install-yes: control refused another entry", "entry 0 is not /i/A now: nothing done" in log,
                   "not refused")
    # A held while the scan comes (A, B -> C, B): on B, whose row moves
    # under C: asked about B; on A, gone: nothing asked
    for case, keys, want in (("install-hold", "down wait:150", "Game B"), ("install-hold-gone", "", None)):
        d = os.path.join(WORK, case + "-bin")
        shutil.rmtree(d, ignore_errors=True)
        os.makedirs(d)
        gi = os.path.join(d, "game-install")
        with open(gi, "w") as f:
            f.write(FAKE_INSTALL)
        os.chmod(gi, 0o755)
        steps = [("ctl", "open install", 1.5)] + ([keys] if keys else []) + ["y wait:100", ("raw", "a:2600"),
                                                                             ("sleep", 3.2)]
        log, _ = run(case, steps, {"BARE_APP_GAME_INSTALL": gi})
        asked = re.findall(r"D dialog: (.*)", log)
        if want:
            expect("%s: asked about the entry A went down on, its row moved" % case,
                   len(asked) == 1 and want in asked[0] and "its row moved while held" in log, str(asked))
        else:
            expect("%s: the entry gone under A: nothing asked" % case,
                   not asked and "A pressed on entry /i/A, let go on entry /i/C: nothing done" in log, str(asked))


def update():
    for case, after in (("update", [("sleep", 4.0)]), ("update-yes", ["down wait:150", "a wait:4000"])):
        d = os.path.join(WORK, case + "-bin")
        shutil.rmtree(d, ignore_errors=True)
        os.makedirs(os.path.join(d, "upd"))
        ab = os.path.join(d, "ab-state")
        with open(ab, "w") as f:
            f.write('#!/bin/sh\n[ -e "$0.slow" ] && sleep 1\n'
                    'case "$1" in release) [ "$2" = a ] && echo SDK=1.0;; *) echo running=a;; esac\n')
        su = os.path.join(d, "system-update")
        with open(su, "w") as f:
            f.write('#!/bin/sh\necho "$*" >> "$0.calls"\n')
        for p in (ab, su):
            os.chmod(p, 0o755)
        rel = os.path.join(d, "sdk-release")
        with open(rel, "w") as f:
            f.write("FIRMWARE=test\n")

        def upd(version):
            import io
            import tarfile
            ini = ("FIRMWARE=test\nVERSION=%s\n" % version).encode()
            with tarfile.open(os.path.join(d, "upd", "u-%s.upd" % version), "w", format=tarfile.USTAR_FORMAT) as t:
                info = tarfile.TarInfo("update.ini")
                info.size = len(ini)
                t.addfile(info, io.BytesIO(ini))

        def change():
            os.unlink(os.path.join(d, "upd", "u-3.0.upd"))
            upd("4.0")
            open(ab + ".slow", "w").close()
        upd("2.0")
        upd("3.0")
        env = {"BARE_APP_AB_STATE": ab, "BARE_APP_SYSTEM_UPDATE": su, "BARE_APP_SDK_RELEASE": rel,
               "BARE_APP_UPDATE_DIRS": os.path.join(d, "upd")}
        log, _ = run(case, [("ctl", "open update", 1.5), ("ctl", "back", 0.8), ("call", change),
                            ("ctl", "open update", 0.4), "a wait:300"] + after, env)
        calls = open(su + ".calls").read() if os.path.exists(su + ".calls") else ""
        expect("%s: the files changed: nothing installed" % case, not calls, calls.strip())
        if case == "update":
            expect("update: the question taken away", "the question's file is gone" in log and
                   "D dialog: taken away" in log, "still asked")
        else:
            expect("update-yes: control refused another file", re.search(r"update file 0 is not .*u-3.0.upd now", log),
                   "not refused")
    # A held on 3.0 while the scan comes: 4.0 added over it (asked about
    # 3.0, its row moved), or 3.0 gone (nothing asked)
    for case, gone in (("update-hold", False), ("update-hold-gone", True)):
        d = os.path.join(WORK, case + "-bin")
        shutil.rmtree(d, ignore_errors=True)
        os.makedirs(os.path.join(d, "upd"))
        ab = os.path.join(d, "ab-state")
        with open(ab, "w") as f:
            f.write('#!/bin/sh\n[ -e "$0.slow" ] && sleep 1\n'
                    'case "$1" in release) [ "$2" = a ] && echo SDK=1.0;; *) echo running=a;; esac\n')
        su = os.path.join(d, "system-update")
        with open(su, "w") as f:
            f.write('#!/bin/sh\necho "$*" >> "$0.calls"\n')
        for p in (ab, su):
            os.chmod(p, 0o755)
        rel = os.path.join(d, "sdk-release")
        with open(rel, "w") as f:
            f.write("FIRMWARE=test\n")

        def upd(version, d=d):
            import io
            import tarfile
            ini = ("FIRMWARE=test\nVERSION=%s\n" % version).encode()
            with tarfile.open(os.path.join(d, "upd", "u-%s.upd" % version), "w", format=tarfile.USTAR_FORMAT) as t:
                info_ = tarfile.TarInfo("update.ini")
                info_.size = len(ini)
                t.addfile(info_, io.BytesIO(ini))

        def change(d=d, ab=ab, gone=gone, upd=upd):
            if gone:
                os.unlink(os.path.join(d, "upd", "u-3.0.upd"))
            upd("4.0")
            open(ab + ".slow", "w").close()
        upd("2.0")
        upd("3.0")
        env = {"BARE_APP_AB_STATE": ab, "BARE_APP_SYSTEM_UPDATE": su, "BARE_APP_SDK_RELEASE": rel,
               "BARE_APP_UPDATE_DIRS": os.path.join(d, "upd")}
        log, _ = run(case, [("ctl", "open update", 1.5), ("ctl", "back", 0.8), ("call", change),
                            ("ctl", "open update", 0.4), ("raw", "a:2600"), ("sleep", 3.2)], env)
        asked = re.findall(r"D dialog: (.*)", log)
        if not gone:
            expect("update-hold: asked about the file A went down on, its row moved",
                   len(asked) == 1 and "3.0" in asked[0] and "its row moved while held" in log, str(asked))
        else:
            expect("update-hold-gone: the file gone under A: nothing asked",
                   not asked and re.search(r"A pressed on file .*u-3.0.upd, let go on file .*u-4.0.upd: nothing done",
                                           log), str(asked))


def update_order():
    import io
    import tarfile
    d = os.path.join(WORK, "update-order-bin")
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(os.path.join(d, "upd"))
    ab, su, rel = (os.path.join(d, n) for n in ("ab-state", "system-update", "sdk-release"))
    with open(ab, "w") as f:
        f.write('#!/bin/sh\ncase "$1" in release) [ "$2" = a ] && printf "FIRMWARE=test\\nBUILT=2026-11-29\\n'
                'SDK=a1b2c3d\\nBARE_APP=x\\nBUILD=476\\n"; [ "$2" = b ] && printf "BUILT=2026-11-28\\n'
                'SDK=877acbb\\n"; exit 0;; *) echo running=a;; esac\n')
    with open(su, "w") as f:
        f.write('#!/bin/sh\necho "$*" >> "$0.calls"\necho "step 1/6 check"\n'
                'tar -xOf "$1" update.ini | sed -n "s/^VERSION=/done /p"\n')
    for p in (ab, su):
        os.chmod(p, 0o755)
    with open(rel, "w") as f:
        f.write("FIRMWARE=test\n")
    files = [("2026-11-29 a1b2c3d", "476"),		# the one that runs: not shown
             ("2026-11-30 ffeeddc", "478"), ("2026-12-30 1111111", "1000"),
             ("2026-11-29 0a0b0c0-dirty", "475-dirty"), ("2026-11-28 0000001", "470"),
             ("2026-11-29 ec7dc7d", None), ("2026-11-23 c4946f8-dirty", None),
             ("2026-11-31 zzzzzzz", "12x"),	# not a build number: none
             ("2026-11-30 dddddd6", "476"),	# the number of the one that runs: not older
             ("2026-11-01 aaaaaaa", None), ("2026-11-02 bbbbbbb", None)]
    for i, (version, build) in enumerate(files):
        ini = ("FIRMWARE=test\nVERSION=%s\nSYSTEM=s\n%s" % (version, "BUILD=%s\n" % build if build else "")).encode()
        with tarfile.open(os.path.join(d, "upd", "f%02d.upd" % i), "w", format=tarfile.USTAR_FORMAT) as t:
            info_ = tarfile.TarInfo("update.ini")
            info_.size = len(ini)
            t.addfile(info_, io.BytesIO(ini))
    env = {"BARE_APP_AB_STATE": ab, "BARE_APP_SYSTEM_UPDATE": su, "BARE_APP_SDK_RELEASE": rel,
           "BARE_APP_UPDATE_DIRS": os.path.join(d, "upd")}
    # A on the first row (build 1000), Yes (the dialog's second button)
    log, _ = run("update-order", [("ctl", "open update", 1.5), "a wait:400", "down wait:150", "a wait:2000"], env)
    rows = [r for r in re.findall(r"\] D update: rows: (.*)", log) if r != "none"]	# none: before the scan
    expect("update-order: by number, older and none under their captions, the 8 newest",
           rows and rows[0] == ("1000 478 476 | older: 475-dirty 470 | no number: 2026-11-31 zzzzzzz "
                                "2026-11-29 ec7dc7d"), str(rows[:1]))
    asked = re.findall(r"D dialog: (.*)", log)
    expect("update-order: the question says the build and its version",
           asked and "(build 1000, 2026-12-30 1111111)" in asked[0], str(asked))
    calls = open(su + ".calls").read() if os.path.exists(su + ".calls") else ""
    expect("update-order: build 1000 installed", calls.strip().endswith("f02.upd"), calls.strip())
    done = re.findall(r"\] D update: done: (.*)", log)
    expect("update-order: what was installed says its build",
           done and done[-1].startswith("The update (build 1000, 2026-12-30 1111111) is installed"), str(done))


def info():
    d = os.path.join(WORK, "info-bin")
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    gi = os.path.join(d, "game-install")
    with open(gi, "w") as f:
        f.write("#!/bin/sh\n[ \"$1\" = scan ] && printf 'entry\\t/i/setup_x.exe\\tinstaller\\t-\\tSetup X\\t-\\t"
                "installer\\n'\nexit 0\n")
    os.chmod(gi, 0o755)
    # A opens it, B closes it, A opens it again (were B nothing, that A
    # would close it: one box)
    log, _ = run("info", [("ctl", "open install", 1.5), "a wait:600", "b wait:600", "a wait:600"],
                 {"BARE_APP_GAME_INSTALL": gi})
    boxes = re.findall(r"D dialog: (.*)", log)
    expect("info: the box asked", len(boxes) >= 1, str(boxes))
    expect("info: its footer says B too", "D footer: B Close | A OK" in log,
           str(re.findall(r"D footer: .*", log)[-4:]))
    expect("info: B closes it, the screen stays (A opens it again)", len(boxes) == 2, str(len(boxes)))


# ---- the Wi-Fi key's length ---------------------------------------------------------

def wifi_key():
    for n, taken in ((7, None), (8, 8), (63, 63), (64, 63)):
        # a letter key (the second row's first, under the digits), then A n times
        steps = [("ctl", "wifi-key Neighbour", 1.5), "down wait:150", "a wait:40 " * n, "f1 wait:1500"]
        log, _ = run("wifi-key-%d" % n, steps)
        done = re.findall(r"kb: done: (\d+) chars", log)
        if taken is None:
            expect("wifi-key %d: refused, the keyboard stays" % n, "kb: refused" in log and
                   "connect to" not in log and "kb: cancel" not in log, str(done))
        else:
            expect("wifi-key %d: %d taken" % (n, taken), done and int(done[-1]) == taken and
                   'connect to "Neighbour" with a new key' in log, str(done))


# as tests/ui_widgets.py's (round 2's R4: the digits' row on top of every page)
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
    """the presses that type a text, from the key in focus (0, 0) and the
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



# ---- the keyboard holds the messages; the captions of empty groups ------------------

def kb_notes():
    """a message while the keyboard is open waits (B-2's review 7): shown once
    it closes; the volume shows at once"""
    log, _ = run("kb-notes", [("ctl", "wifi-key Neighbour", 1.5), ("ctl", "notify wifi-failed 0", 0.5),
                              ("ctl", "notify volume 40", 0.6), ("sleep", 1.0), "b wait:1500"])
    at_b = log.find("D kb: cancel")
    msgs = [m.start() for m in re.finditer(r"note: message: ", log)]
    expect("kb-notes: a message waits for the keyboard", "waits for the keyboard" in log and at_b > 0 and
           msgs and all(m > at_b for m in msgs), "shown while it was open")
    expect("kb-notes: the volume comes at once", re.search(r"note: level 40", log[:at_b] if at_b > 0 else ""),
           "no level while open")


def captions():
    """a group's caption only over rows of it; looking: the spinner after
    "Available" or, with none available, at the switch (B-2's review 11)"""
    log, _ = run("captions-wifi", [("ctl", "open wifi", 2.5)], {"BARE_APP_SIM_WIFI_NETS": "1"})
    st = re.findall(r"D wifi: \d+ networks: .*captions (\S+), spinner (.*)", log)
    expect("captions: Wi-Fi with one network: its caption only", st and all(c == "C--" for c, _ in st), str(st[-3:]))
    expect("captions: Wi-Fi scanning, none available: the spinner at the switch",
           any(sp == "at the switch" for _, sp in st) and not any(sp == "after Available" for _, sp in st),
           str(st[-3:]))
    log, _ = run("captions-bt", [("ctl", "open bluetooth", 0.4)], {"BARE_APP_SIM_BT_DEVS": "2"})
    st = re.findall(r"D bt: \d+ devices: .*captions (\S+), spinner (.*)", log)
    expect("captions: Bluetooth with none nearby: no caption of them", st and all(c[2] == "-" for c, _ in st),
           str(st[-3:]))
    expect("captions: Bluetooth looking, none nearby: the spinner at the switch",
           any(sp == "at the switch" for _, sp in st), str(st[-3:]))


ALL = {"wifi-forget": wifi_forget, "wifi-a": wifi_a, "wifi-move": wifi_move, "bt-forget": bt_forget,
       "bt-a": bt_a, "bt-move": bt_move, "bt-pin": bt_pin,
       "files-menu": files_menu, "files-rename": files_rename, "install": install, "update": update,
       "update-order": update_order, "info": info,
       "wifi-key": wifi_key, "kb-notes": kb_notes, "captions": captions}
for c in CASES or ALL:
    ALL[c]()
if not os.environ.get("UI_ROWS_KEEP"):
    shutil.rmtree(WORK, ignore_errors=True)
if failures:
    print("\n".join("FAIL " + f for f in failures))
    sys.exit(1)
print("ok")
