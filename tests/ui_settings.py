#!/usr/bin/env python3
"""
The settings after the plan's stage B-1 (docs/ARCHITECTURE.md "Сетка
экранов", invariants 10 and 14; B1, B2, B11):

  1. every setting is somewhere (invariant 14): each category's rows as the
     screen logs them ("D settings: rows of Sound: Volume | Output") are the
     table below, in that order; the categories in the order of B2;
  2. one volume (B1): the Sound row shows the volume of the output heard
     now; the output chosen by hand (A on "Output": speaker, headphones)
     switches it to that output's own, the first one's comes back with it;
     the volume keys while the screen is open move the row too; Bluetooth's
     auto disconnect: minutes from the file shown as they are, A the next
     one up (7: 10; above the last: never); auto sleep the same (above the
     last: off);
  3. the mark of a value changed (invariant 10): the frame limit of a game
     moved off its own gets "• " and X ("Reset") in the hints; X takes both
     away; the controls' rows the same;
  4. the editor (B11): a file in Windows-1251 opens (as CP1251), saved
     unchanged is the same bytes; a Latin-1 one is not opened (it says why);
  5. B12: the hints of every footer met above in one order (Y, X, the other
     buttons, the arrows, B, A); the quick menu open on home stays when
     home is built again (its games changed: the FIFO's reload).

Runs bare_app -p pc-mem -v, English, with a scripted gamepad and its FIFO.
usage: ui_settings.py BARE_APP FAKE_GAME WORKDIR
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
failures = []
ALL_FOOTERS = []

# invariant 14 for the PC's build (pc_defconfig): where each setting is now
# (the categories in B2's order; Battery has no rows without a battery;
# round 2 removed Bluetooth's "Device name" (R7) and Games' one row "Controls
# at the start" (R10) on purpose; Games came back in round 2's run 2 as the
# list of games, rows of its own: tests/ui_games.py)
TABLE = [
    ("Wi-Fi", ["Wi-Fi", "IP address"]),
    ("Bluetooth", ["Bluetooth", "Auto disconnect", "Adapter"]),	# no "Device name": round 2's R7, removed on purpose
    ("Screen", ["Brightness"]),
    ("Sound", ["Volume", "Output"]),
    ("Devices", ["Pad triggers", "Motion sensor", "Input test"]),
    # the list of games: no settings rows (its rows are games: tests/ui_games.py); its
    # only setting, "Controls at the start", removed on purpose (round 2's R10)
    ("Games", []),
    ("Battery", []),
    # no "Platform" (round 4, the user's word); "Device" hidden without a model (the simulator)
    ("System", ["Language", "Date and time", "Stress test"]),
]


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


def run(steps, games=False, home_files=None, pf="pc-mem", extra=None, conf=None):
    shutil.rmtree(WORK, ignore_errors=True)
    home = os.path.join(WORK, "home")
    os.makedirs(home)
    if conf is not None:	# the settings file it starts with
        with open(os.path.join(WORK, "bare_app.conf"), "w") as f:
            f.write(conf)
    for name, data in (home_files or {}).items():
        with open(os.path.join(home, name), "wb") as f:
            f.write(data)
    gdir = os.path.join(WORK, "games")
    if games:
        os.makedirs(os.path.join(gdir, "g00"))
        with open(os.path.join(gdir, "g00", "game.ini"), "w") as f:
            f.write("name = Game 00\nexe = %s\nfps_limit = 30\n" % FAKE)
    env = dict(os.environ)
    env.update({
        "HOME": home,
        "BARE_APP_CONFIG": os.path.join(WORK, "bare_app.conf"),
        "BARE_APP_CTL": os.path.join(WORK, "ctl"),
        "BARE_APP_NATIVE_DIRS": gdir,
        "BARE_APP_NATIVE_DATA": os.path.join(WORK, "data"),
        "BARE_APP_WINE_GAMES": os.path.join(WORK, "none"),
        "BARE_APP_LANG": "en",
    })
    env.update(uicheck.ENV)
    env.update(extra or {})
    env.pop("BARE_APP_SHOT", None)
    logpath = os.path.join(WORK, "log")
    with open(logpath, "w") as log:
        p = subprocess.Popen([BARE_APP, "--platform", pf, "-v"], stdin=subprocess.PIPE,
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
    files = {}
    for name in (home_files or {}):
        with open(os.path.join(home, name), "rb") as f:
            files[name] = f.read()
    if conf is not None and os.path.exists(env["BARE_APP_CONFIG"]):
        with open(env["BARE_APP_CONFIG"]) as f:
            files["bare_app.conf"] = f.read()
    with open(logpath, errors="replace") as f:
        text = f.read()
    ALL_FOOTERS.extend(re.findall(r"\] D footer: (.*)", text))
    uicheck.verify("run of %s" % " ".join(s if isinstance(s, str) else s[1] for s in steps)[:50], text, failures)
    return text, files


def expect(name, cond, why):
    print("%-60s %s" % (name, "ok" if cond else "FAIL: " + why))
    if not cond:
        failures.append("%s: %s" % (name, why))


# 1. invariant 14: every category, its rows
log, _ = run([("ctl", "open settings"), " ".join("down wait:250" for _ in range(len(TABLE)))])
seen = {}
for m in re.finditer(r"\] D settings: rows of ([^:]+): (.*)", log):
    seen[m.group(1)] = [r for r in m.group(2).split(" | ") if r]
order = [c for c, _ in TABLE]
got_order = [c for c in dict.fromkeys(m.group(1) for m in re.finditer(r"\] D settings: rows of ([^:]+):", log))]
expect("the categories in B2's order", got_order == order, "%s" % got_order)
for cat, rows in TABLE:
    expect("rows of %s" % cat, seen.get(cat) == rows, "%s, wanted %s" % (seen.get(cat), rows))

# 2. B1: one volume, the output's own
VOL = re.compile(r"\] D settings: volume (-?\d+)% of sink (\d)")
log, _ = run([("ctl", "open settings"), "down wait:250 down wait:250 down wait:250 right wait:400",
              "right wait:250 right wait:250",				# the speaker's: +10
              "down wait:250 a wait:400 a wait:400",		# Output: Speaker, Headphones
              "up wait:250 left wait:250",				# the headphones': -5
              "down wait:250 a wait:400 a wait:400",		# Auto, Speaker
              "vol+ wait:500"])					# the key: the speaker's +5
vols = [(int(a), int(b)) for a, b in VOL.findall(log)]
speaker = [v for v, s in vols if s == 0]
phones = [v for v, s in vols if s == 1]
expect("B1: the speaker's volume shown", len(speaker) >= 2, "%s" % vols)
expect("B1: the headphones' own shown once they are the output", len(phones) >= 1, "%s" % vols)
if len(speaker) >= 3 and phones:
    first = speaker[0]
    expect("B1: Right on the row: the speaker's +10", first + 10 in speaker, "%s" % vols)
    expect("B1: the headphones' level is theirs, not the speaker's",
           phones[0] != first + 10 or phones[-1] == phones[0] - 5, "%s" % vols)
    expect("B1: back to the speaker: its own again, then the key's +5",
           speaker[-1] == first + 15, "speaker levels %s" % speaker)

# 2b. Bluetooth's auto disconnect: minutes the settings file has that are
# none of the choices are shown as they are; A goes to the next one up (7:
# 10, then round the list; 31, above the last: never), the file keeps it
IDLE_SHOWN = re.compile(r"\] D settings: auto disconnect: (.*)")
IDLE_ACT = re.compile(r"\] D control: action set-bt-idle (-?\d+)")
for start, shown, acts in ((7, ["7 min", "10 min", "15 min", "30 min", "Never", "5 min"], [10, 15, 30, 0, 5]),
                           (31, ["31 min", "Never"], [0]),
                           (10, ["10 min", "15 min"], [15])):
    log, files = run([("ctl", "open settings"), "down wait:250 right wait:400 down wait:250",
                      " ".join("a wait:400" for _ in acts)], conf="bt_idle=%d\n" % start)
    got_shown = IDLE_SHOWN.findall(log)
    got_acts = [int(a) for a in IDLE_ACT.findall(log)]
    expect("auto disconnect from %d: shown %s" % (start, ", ".join(shown)), got_shown == shown, "%s" % got_shown)
    expect("auto disconnect from %d: A sets %s" % (start, acts), got_acts == acts, "%s" % got_acts)
    expect("auto disconnect from %d: the file keeps %d" % (start, acts[-1]),
           "bt_idle=%d\n" % acts[-1] in files.get("bare_app.conf", ""), "%r" % files.get("bare_app.conf"))

# 2c. auto sleep (Screen), the same rule (off, 3, 5, 10, 30): minutes the
# settings file has that are none of the choices are shown as they are; A
# goes to the next one up (7: 10, then round the list; 31, above the last:
# off), the file keeps it; the row is there with a suspend command only
SLEEP_SHOWN = re.compile(r"\] D settings: auto sleep: (.*)")
SLEEP_ACT = re.compile(r"\] D control: action set-auto-sleep (-?\d+)")
for start, shown, acts in ((7, ["after 7 min", "after 10 min", "after 30 min", "Off", "after 3 min", "after 5 min"],
                            [10, 30, 0, 3, 5]),
                           (31, ["after 31 min", "Off"], [0]),
                           (4, ["after 4 min", "after 5 min"], [5]),
                           (5, ["after 5 min", "after 10 min"], [10])):
    log, files = run([("ctl", "open settings"), "down wait:250 down wait:250 right wait:400 down wait:250",
                      " ".join("a wait:400" for _ in acts)], conf="auto_sleep=%d\n" % start,
                     extra={"BARE_APP_SUSPEND": "/bin/true"})
    got_shown = SLEEP_SHOWN.findall(log)
    got_acts = [int(a) for a in SLEEP_ACT.findall(log)]
    expect("auto sleep from %d: shown %s" % (start, ", ".join(shown)), got_shown == shown, "%s" % got_shown)
    expect("auto sleep from %d: A sets %s" % (start, acts), got_acts == acts, "%s" % got_acts)
    expect("auto sleep from %d: the file keeps %d" % (start, acts[-1]),
           "auto_sleep=%d\n" % acts[-1] in files.get("bare_app.conf", ""), "%r" % files.get("bare_app.conf"))

# 3. invariant 10: the mark and X
log, _ = run(["wait:2500 y wait:900 down wait:300", "right wait:400", "x wait:400",
              "up wait:300 a wait:900 down wait:300 down wait:300 right wait:400", "x wait:400"], games=True)
values = re.findall(r"\] D value: (.*)", log)
foot = re.findall(r"\] D footer: (.*)", log)
expect("invariant 10: 35 FPS marked", "• 35 FPS" in values, "values %s" % values[-6:])
expect("invariant 10: X back to 30 FPS, unmarked", "30 FPS" in values[values.index("• 35 FPS"):]
       if "• 35 FPS" in values else False, "values %s" % values[-6:])
# X exactly while the frame limit is marked: the footers in the order they
# came, each after the value shown last (B-1's review: "any footer without
# X" passed a mutation that always shows X)
state, by_state = None, {"plain": [], "marked": [], "reset": []}
for kind, text in re.findall(r"\] D (value|footer): (.*)", log):
    if kind == "value":
        if "FPS" in text:
            state = "marked" if text.startswith("\u2022") else ("reset" if state == "marked" else "plain")
        else:
            state = None	# the controls' values: another screen
    elif state and "Change" in text:
        by_state[state].append(text)
expect("invariant 10: X while the limit is marked", by_state["marked"] and
       all(t.startswith("X Reset") for t in by_state["marked"]), "%s" % by_state["marked"])
expect("invariant 10: no X before it is changed, none after X",
       by_state["reset"] and all(not t.startswith("X ") for t in by_state["plain"] + by_state["reset"]),
       "plain %s, reset %s" % (by_state["plain"][-2:], by_state["reset"][-2:]))
expect("invariant 10: a control moved is marked", any(v.startswith("• ") and "FPS" not in v for v in values),
       "values %s" % values[-6:])

# 4. B11: the editor and the encodings
# every byte of Windows-1251 but 0x98 once, apart (B-2's review 5: a letter of
# another language inside a Russian word is not Windows-1251's Russian)
cp = ("Привет, мир!\r\nСтрока два: Ёё № «кавычки» — тире\n").encode("cp1251") + \
     b" ".join(bytes([b]) for b in range(0x80, 0x100) if b != 0x98) + b"\n"
latin = "caf\xe9 na\xefve r\xe9sum\xe9\n".encode("latin-1")
utf = "Привет, мир\n".encode("utf-8")
log, files = run([("ctl", "open files"), "down wait:300 a wait:1200 f1:100 wait:1500 b wait:800",
                  "down wait:300 a wait:1200", "down wait:300 a wait:1200"],
                 home_files={"a1251.txt": cp, "b-latin1.txt": latin, "c-utf8.txt": utf})
expect("B11 (review): the UTF-8 file says UTF-8 in the title", "title: c-utf8.txt  (UTF-8)" in log,
       "no encoding in the title")
expect("B11: the CP1251 file opened as CP1251", "a1251.txt (CP1251)" in log, "not opened as CP1251")
expect("B11: saved unchanged: the same bytes", files.get("a1251.txt") == cp,
       "%d bytes, was %d" % (len(files.get("a1251.txt", b"")), len(cp)))
expect("B11: it was saved", "files: save" in log or "save:" in log, "no save in the log")
expect("B11: the Latin-1 file not opened, said why", "b-latin1.txt: not UTF-8 nor CP1251" in log,
       "opened or nothing said")
expect("B11: the Latin-1 file untouched", files.get("b-latin1.txt") == latin, "changed")

# B-1's review: what is not Windows-1251 is not opened as it (each one
# alone in a folder: A opens it)
OTHERS = {"koi8": "Привет, мир! Строка два.\n".encode("koi8-r"),
          "cp866": "Привет, мир! Строка два.\n".encode("cp866"),
          "latin3": "Le caf\xe9\xe9\xe9 est tr\xe8s bon\n".encode("latin-1"),
          "short1251": "Да\n".encode("cp1251")}
for name, data in OTHERS.items():
    log, files = run([("ctl", "open files"), "down wait:300 a wait:1200"], home_files={name + ".txt": data})
    expect("B11 (review): %s not opened, said why" % name, "%s.txt: not UTF-8 nor CP1251" % name in log and
           "(CP1251)" not in log, "opened as CP1251 or nothing said")

# 5. B12: one order of the hints; the quick menu over home built again


def rank(button):
    if button == "Y":
        return 0
    if button == "X":
        return 1
    if button[:1] == "B" and (len(button) == 1 or ord(button[1]) >= 0x80):
        return 4
    if button[:1] == "A" and (len(button) == 1 or ord(button[1]) >= 0x80):
        return 5
    if any(ord(c) >= 0xf000 for c in button):	# the arrows (Font Awesome's)
        return 3
    return 2


bad = []
for line in set(ALL_FOOTERS):
    ranks = [rank(h.split(" ")[0]) for h in line.split(" | ") if h]
    if ranks != sorted(ranks):
        bad.append(line)
expect("B12: the hints in one order (%d footers)" % len(set(ALL_FOOTERS)), not bad and ALL_FOOTERS,
       "out of order: %s" % bad[:4])
log, _ = run(["wait:2500 f6:100 wait:700", ("ctl", "reload"), "down wait:400 down wait:400"], games=True)
tail = log.split("reload", 1)[-1]
expect("B12: home built again under the quick menu", "D screens: screen 0" in tail, "home not built again")
rebuilt = tail.split("D screens: screen 0", 1)[-1]
expect("B12: the quick menu stays, its rows take the keys",
       re.search(r"\] D footer: .*B Close", rebuilt) is not None and "focus:" in rebuilt,
       "after the rebuild the keys went to home: %s" % re.findall(r"\] D footer: (.*)", rebuilt)[-2:])

# round 2's R5: "The device in a browser" with its server (the test places of
# ctl_web): the PIN's row in sight as the screen opens, on both grids; the
# rows in the order the mode, the PIN, Wi-Fi, the cable, the server
def web_places():
    d = os.path.join(os.path.dirname(WORK.rstrip("/")), os.path.basename(WORK.rstrip("/")) + "-web")
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(os.path.join(d, "udc", "x"))
    os.makedirs(os.path.join(d, "card"))
    with open(os.path.join(d, "udc", "x", "state"), "w") as f:
        f.write("not attached\n")
    script = os.path.join(d, "S43web")
    with open(script, "w") as f:
        f.write("#!/bin/sh\nexit 0\n")
    os.chmod(script, 0o755)
    return d, {"BARE_APP_WEB_PIN": os.path.join(d, "pin"), "BARE_APP_WEB_SERVICE": script,
               "BARE_APP_WEB_PIDFILE": os.path.join(d, "pid"), "BARE_APP_WEB_MODE_FILE": os.path.join(d, "mode"),
               "BARE_APP_WEB_UDC": os.path.join(d, "udc"), "BARE_APP_WEB_CARD_RW": os.path.join(d, "card"),
               "BARE_APP_WEB_WIFI": "nosuchif"}


for pf in ("pc-mem", "pc-wide"):
    wd, wenv = web_places()
    log, _ = run([("ctl", "open web"), "wait:1500"], pf=pf, extra=wenv)
    sight = re.findall(r"\] D web: the PIN's row (in sight|out of sight)", log)
    expect("R5 %s: the PIN's row in sight as the screen opens" % pf, sight[:1] == ["in sight"], str(sight))
    shutil.rmtree(wd, ignore_errors=True)

# round 3's review: a slider moves its own setting and only it (the
# brightness's Right sets the brightness, the volume's the volume), in the
# quick menu and in the settings; the actions as control logs them
ACT = re.compile(r"\] D control: action (set-brightness|set-volume) (-?\d+)")


def sliders(steps):
    sysd = os.path.join(os.path.dirname(WORK.rstrip("/")), os.path.basename(WORK.rstrip("/")) + "-sys")
    shutil.rmtree(sysd, ignore_errors=True)
    os.makedirs(os.path.join(sysd, "backlight"))
    for k, v in {"brightness": "64", "max_brightness": "255", "bl_power": "0"}.items():
        with open(os.path.join(sysd, "backlight", k), "w") as f:
            f.write(v + "\n")
    log, _ = run(steps, extra={"BARE_APP_SIM_BACKLIGHT": os.path.join(sysd, "backlight")})
    shutil.rmtree(sysd, ignore_errors=True)
    return [(a, int(v)) for a, v in ACT.findall(log)]


acts = sliders(["f6:100 wait:500", "right wait:300 right wait:300",	# the brightness (the first row)
                "down wait:300 right wait:300 left wait:300", "b wait:300"])	# the volume
names = [a for a, _ in acts]
expect("sliders: the quick menu's brightness sets the brightness only, the volume the volume",
       names == ["set-brightness", "set-brightness", "set-volume", "set-volume"], "%s" % acts)
if names == ["set-brightness", "set-brightness", "set-volume", "set-volume"]:
    expect("sliders: the quick menu's steps of 5 %", acts[1][1] - acts[0][1] == 5 and acts[3][1] - acts[2][1] == -5,
           "%s" % acts)
acts = sliders([("ctl", "open settings"), "down wait:250 down wait:250 right wait:400",	# Screen: Brightness
                "right wait:300", "b wait:300 down wait:250 right wait:400",		# Sound: Volume
                "right wait:300 right wait:300"])
names = [a for a, _ in acts]
expect("sliders: the settings' brightness sets the brightness only, the volume the volume",
       names == ["set-brightness", "set-volume", "set-volume"], "%s" % acts)

shutil.rmtree(WORK, ignore_errors=True)
if failures:
    print("\n".join("FAIL " + f for f in failures))
    sys.exit(1)
print("ok")
