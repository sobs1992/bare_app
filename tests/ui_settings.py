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
     the volume keys while the screen is open move the row too;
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

BARE_APP, FAKE, WORK = sys.argv[1:4]
failures = []
ALL_FOOTERS = []

# invariant 14 for the PC's build (pc_defconfig): where each setting is now
# (the categories in B2's order; Battery has no rows without a battery)
TABLE = [
    ("Wi-Fi", ["Wi-Fi", "IP address"]),
    ("Bluetooth", ["Bluetooth", "Adapter", "Device name"]),
    ("Screen", ["Brightness"]),
    ("Sound", ["Volume", "Output"]),
    ("Devices", ["Pad triggers", "Motion sensor", "Input test"]),
    ("Games", ["Controls at the start"]),
    ("Battery", []),
    ("System", ["Language", "Date and time", "Platform"]),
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


def run(steps, games=False, home_files=None):
    shutil.rmtree(WORK, ignore_errors=True)
    home = os.path.join(WORK, "home")
    os.makedirs(home)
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
    env.pop("BARE_APP_SHOT", None)
    logpath = os.path.join(WORK, "log")
    with open(logpath, "w") as log:
        p = subprocess.Popen([BARE_APP, "--platform", "pc-mem", "-v"], stdin=subprocess.PIPE,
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
    with open(logpath, errors="replace") as f:
        text = f.read()
    ALL_FOOTERS.extend(re.findall(r"\] D footer: (.*)", text))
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

# 3. invariant 10: the mark and X
log, _ = run(["wait:2500 y wait:900 down wait:300", "right wait:400", "x wait:400",
              "up wait:300 a wait:900 down wait:300 down wait:300 right wait:400", "x wait:400"], games=True)
values = re.findall(r"\] D value: (.*)", log)
foot = re.findall(r"\] D footer: (.*)", log)
expect("invariant 10: 35 FPS marked", "• 35 FPS" in values, "values %s" % values[-6:])
expect("invariant 10: X back to 30 FPS, unmarked", "30 FPS" in values[values.index("• 35 FPS"):]
       if "• 35 FPS" in values else False, "values %s" % values[-6:])
expect("invariant 10: X in the hints only while marked",
       any(l.startswith("X Reset") for l in foot) and
       any("FPS" not in l and l.startswith("B Back | ") for l in foot), "footers %s" % foot[-8:])
expect("invariant 10: a control moved is marked", any(v.startswith("• ") and "FPS" not in v for v in values),
       "values %s" % values[-6:])

# 4. B11: the editor and the encodings
cp = ("Привет, мир!\r\nСтрока два: Ёё № «кавычки» — тире\n").encode("cp1251") + \
     bytes(b for b in range(0x80, 0x100) if b != 0x98) + b"\n"
latin = "caf\xe9 na\xefve r\xe9sum\xe9\n".encode("latin-1")
log, files = run([("ctl", "open files"), "down wait:300 a wait:1200 f1:100 wait:1500 b wait:800",
                  "down wait:300 a wait:1200"], home_files={"a1251.txt": cp, "b-latin1.txt": latin})
expect("B11: the CP1251 file opened as CP1251", "a1251.txt (CP1251)" in log, "not opened as CP1251")
expect("B11: saved unchanged: the same bytes", files.get("a1251.txt") == cp,
       "%d bytes, was %d" % (len(files.get("a1251.txt", b"")), len(cp)))
expect("B11: it was saved", "files: save" in log or "save:" in log, "no save in the log")
expect("B11: the Latin-1 file not opened, said why", "b-latin1.txt: not UTF-8 nor CP1251" in log,
       "opened or nothing said")
expect("B11: the Latin-1 file untouched", files.get("b-latin1.txt") == latin, "changed")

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

shutil.rmtree(WORK, ignore_errors=True)
if failures:
    print("\n".join("FAIL " + f for f in failures))
    sys.exit(1)
print("ok")
