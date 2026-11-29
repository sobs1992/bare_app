#!/usr/bin/env python3
"""
The devices' descriptions the controls screen draws (src/gui/devices/*.ini,
widgets/padmap.c; round 2's c290: "for other devices it must be easy to
change"): each one checked as the drawing will read it.

  - the format: [device] keys known, [controls] lines "id shape x y w h
    [text]", ids the recipes' (up..y, l1..r2, select, start, menu, f1..f6,
    vol+, vol-, power, stick, rstick; dpad: up, down, left, right; "-" a
    decoration), shapes known, sizes positive, no id twice;
  - the ids against the platform's driver (driver = FILE: TABLE...; the
    evdev tables' GP_*, the axes' GP_AXIS_L* = stick, R* = rstick; sticks =
    ...): every id the driver has is a control here, or absent (this model
    has not got it), or hidden (on the device, not on its front), and no
    control is one the driver has not;
  - the groups (group = NAME: ID... side=left|right: labelled as one
    block of rows): buttons drawn here, none in two groups;
  - the drawing: every control inside the body (its rounded corners, its
    parts: a pad's grips), a shoulder on the top edge (its bottom on it,
    within the body's width); no two controls overlap, none overlaps the
    screen's frame; the frame inside the body, the screen inside the frame.

usage: devices.py [DIR]   (DIR: src/gui/devices; the tree's src/ is beside it)
Exit 0 all good, 1 a problem (each said).
"""
import math
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEVICES = os.path.join(HERE, "..", "src", "gui", "devices")
SRC = os.path.join(HERE, "..")

BUTTONS = ["up", "down", "left", "right", "a", "b", "x", "y", "l1", "r1", "l2", "r2", "select", "start", "menu",
           "f1", "f2", "f3", "f4", "f5", "f6", "vol+", "vol-", "power"]
STICKS = ["stick", "rstick"]
IDS = BUTTONS + STICKS
SHAPES = ["circle", "pill", "rect", "dpad", "stick", "shoulder", "grille"]
KEYS = ["name", "body", "color", "frame", "screen", "part", "driver", "sticks", "absent", "hidden", "guess", "group"]
GP = {"GP_UP": "up", "GP_DOWN": "down", "GP_LEFT": "left", "GP_RIGHT": "right", "GP_A": "a", "GP_B": "b",
      "GP_X": "x", "GP_Y": "y", "GP_L1": "l1", "GP_R1": "r1", "GP_L2": "l2", "GP_R2": "r2",
      "GP_SELECT": "select", "GP_START": "start", "GP_MENU": "menu", "GP_F1": "f1", "GP_F2": "f2",
      "GP_F3": "f3", "GP_F4": "f4", "GP_F5": "f5", "GP_F6": "f6", "GP_VOL_UP": "vol+", "GP_VOL_DOWN": "vol-",
      "GP_POWER": "power", "GP_AXIS_LX": "stick", "GP_AXIS_LY": "stick", "GP_AXIS_RX": "rstick",
      "GP_AXIS_RY": "rstick"}
GAP = 0.3	# mm between two controls at least


def strip(line):
    return line.split("#", 1)[0].split(";", 1)[0].strip()


def parse(path):
    """{name, body, color, frame, screen, parts[], driver, sticks[], absent[],
    hidden[], guess[], controls[(id, shape, x, y, w, h, text, line)]}, problems[]"""
    d = {"parts": [], "controls": [], "absent": [], "hidden": [], "guess": [], "sticks": [], "groups": []}
    bad = []
    section = None
    with open(path, encoding="utf-8") as f:
        for n, raw in enumerate(f, 1):
            line = strip(raw)
            if not line:
                continue
            m = re.fullmatch(r"\[(\w+)\]", line)
            if m:
                section = m.group(1)
                if section not in ("device", "controls"):
                    bad.append("line %d: unknown section [%s]" % (n, section))
                continue
            if section == "device":
                if "=" not in line:
                    bad.append("line %d: not key = value: %s" % (n, line))
                    continue
                k, v = (s.strip() for s in line.split("=", 1))
                if k not in KEYS:
                    bad.append("line %d: unknown key %s" % (n, k))
                elif k in ("body", "frame", "screen", "part"):
                    try:
                        nums = [float(x) for x in v.split()]
                    except ValueError:
                        bad.append("line %d: %s: not numbers: %s" % (n, k, v))
                        continue
                    want = 3 if k == "body" else 5
                    if len(nums) != want or any(x < 0 for x in nums[-3:]):
                        bad.append("line %d: %s: %d numbers, the sizes not negative" % (n, k, want))
                    elif k == "part":
                        d["parts"].append(nums)
                    else:
                        d[k] = nums
                elif k == "color":
                    if not re.fullmatch(r"[0-9a-fA-F]{6} [0-9a-fA-F]{6}", v):
                        bad.append("line %d: color: two RRGGBB" % n)
                    d[k] = v
                elif k == "group":
                    # NAME: ID... side=left|right (labelled as one block of rows)
                    m = re.fullmatch(r"(\w+):\s*(.*)", v)
                    words = m.group(2).split() if m else []
                    sides = [w[5:] for w in words if w.startswith("side=")]
                    ids = [w for w in words if not w.startswith("side=")]
                    if not m or len(sides) != 1 or sides[0] not in ("left", "right") or len(ids) < 2 or \
                            any(i not in BUTTONS for i in ids) or len(set(ids)) != len(ids):
                        bad.append("line %d: group: NAME: two buttons' ids at least, side=left or right" % n)
                    else:
                        d["groups"].append((m.group(1), ids, sides[0], n))
                elif k in ("absent", "hidden", "guess", "sticks"):
                    d[k] = v.split()
                    for i in d[k]:
                        if i not in IDS:
                            bad.append("line %d: %s: unknown id %s" % (n, k, i))
                else:
                    d[k] = v
            elif section == "controls":
                parts = line.split()
                if len(parts) < 6:
                    bad.append("line %d: id shape x y w h [text]: %s" % (n, line))
                    continue
                cid, shape = parts[0], parts[1]
                try:
                    x, y, w, h = (float(p) for p in parts[2:6])
                except ValueError:
                    bad.append("line %d: not numbers: %s" % (n, line))
                    continue
                rest = parts[6:]
                sides = [t for t in rest if t.startswith("label=")]
                text = " ".join(t for t in rest if not t.startswith("label="))
                for t in sides:
                    if t[6:] not in ("left", "right", "top", "bottom"):
                        bad.append("line %d: %s: left, right, top or bottom" % (n, t))
                if len(sides) > 1 or len(text.split()) > 1:
                    bad.append("line %d: one text, one label= at most" % n)
                if shape not in SHAPES:
                    bad.append("line %d: unknown shape %s" % (n, shape))
                if shape == "dpad" and cid != "dpad":
                    bad.append("line %d: a dpad's id is dpad" % n)
                elif shape == "grille" and cid != "-":
                    bad.append("line %d: a grille is a decoration: id -" % n)
                elif shape not in ("dpad", "grille") and cid not in IDS:
                    bad.append("line %d: unknown id %s" % (n, cid))
                if shape in ("stick",) and cid not in STICKS or cid in STICKS and shape != "stick":
                    bad.append("line %d: a stick is stick or rstick, drawn as a stick" % n)
                if w <= 0 or h <= 0 or (shape == "dpad" and h >= w):
                    bad.append("line %d: sizes: %s" % (n, line))
                d["controls"].append((cid, shape, x, y, w, h, text, n))
            else:
                bad.append("line %d: outside a section" % n)
    for k in ("name", "body", "color"):
        if k not in d:
            bad.append("no %s" % k)
    if ("frame" in d) != ("screen" in d):
        bad.append("a frame and a screen, or neither")
    ids = ids_of(d)
    for i in set(ids):
        if ids.count(i) > 1:
            bad.append("%s twice" % i)
    return d, bad


def ids_of(d):
    out = []
    for c in d["controls"]:
        if c[0] == "dpad":
            out += ["up", "down", "left", "right"]
        elif c[0] != "-":
            out.append(c[0])
    return out


def driver_ids(d):
    """the ids the driver's tables name (None: no driver said), problems"""
    if "driver" not in d:
        return None, ["no driver = FILE: TABLE..."]
    m = re.fullmatch(r"(\S+):\s*(.+)", d["driver"])
    if not m:
        return None, ["driver: FILE: TABLE..."]
    path = os.path.join(SRC, m.group(1))
    try:
        text = open(path, encoding="utf-8").read()
    except OSError as e:
        return None, ["driver: %s" % e]
    ids, bad = set(d["sticks"]), []
    for table in m.group(2).split():
        t = re.search(r"\b%s\[\]\s*=\s*\{(.*?)\n\};" % re.escape(table), text, re.S)
        if not t:
            bad.append("driver: no table %s in %s" % (table, m.group(1)))
            continue
        for name in re.findall(r"\bGP_[A-Z0-9_]+\b", t.group(1)):
            if name in GP:
                ids.add(GP[name])
            elif name not in ("GP_AXIS_COUNT", "GP_COUNT"):
                bad.append("driver: %s: unknown %s" % (table, name))
    return ids, bad


def rect(c):
    _, shape, x, y, w, h = c[:6]
    return (x - w / 2, y - h / 2, x + w / 2, y + h / 2)


def in_rounded(px, py, x1, y1, x2, y2, r):
    if px < x1 - 1e-6 or px > x2 + 1e-6 or py < y1 - 1e-6 or py > y2 + 1e-6:
        return False
    cx = min(max(px, x1 + r), x2 - r)
    cy = min(max(py, y1 + r), y2 - r)
    return (px - cx) ** 2 + (py - cy) ** 2 <= r * r + 1e-6


def body_shapes(d):
    w, h, r = d["body"]
    out = [(0, 0, w, h, r)]
    for cx, cy, pw, ph, pr in d["parts"]:
        out.append((cx - pw / 2, cy - ph / 2, cx + pw / 2, cy + ph / 2, pr))
    return out


def points(c):
    """points of a control's outline (a round one: its circle)"""
    _, shape, x, y, w, h = c[:6]
    if shape in ("circle", "stick"):
        return [(x + w / 2 * math.cos(a * math.pi / 18), y + h / 2 * math.sin(a * math.pi / 18)) for a in range(36)]
    x1, y1, x2, y2 = rect(c)
    if shape == "pill":
        r = min(w, h) / 2
        pts = []
        for cx, cy, a0 in ((x1 + r, y1 + r, 180), (x2 - r, y1 + r, 270), (x2 - r, y2 - r, 0), (x1 + r, y2 - r, 90)):
            pts += [(cx + r * math.cos(math.radians(a0 + k * 10)), cy + r * math.sin(math.radians(a0 + k * 10)))
                    for k in range(10)]
        return pts
    return [(x1, y1), (x2, y1), (x1, y2), (x2, y2), ((x1 + x2) / 2, y1), ((x1 + x2) / 2, y2)]


def inside_body(d, c):
    shapes = body_shapes(d)
    return all(any(in_rounded(px, py, *s) for s in shapes) for px, py in points(c))


def overlap(a, b):
    ra, rb = rect(a), rect(b)
    if ra[2] + GAP <= rb[0] or rb[2] + GAP <= ra[0] or ra[3] + GAP <= rb[1] or rb[3] + GAP <= ra[1]:
        return False
    round_a, round_b = a[1] in ("circle", "stick"), b[1] in ("circle", "stick")
    if round_a and round_b:
        return math.hypot(a[2] - b[2], a[3] - b[3]) < (a[4] + b[4]) / 2 + GAP
    if round_a or round_b:
        r, o = (a, b) if round_a else (b, a)
        x1, y1, x2, y2 = rect(o)
        nx, ny = min(max(r[2], x1), x2), min(max(r[3], y1), y2)
        return math.hypot(r[2] - nx, r[3] - ny) < r[4] / 2 + GAP
    return True


def check(path):
    d, bad = parse(path)
    if "body" not in d:
        return d, bad
    ids = set(ids_of(d))
    drv, why = driver_ids(d)
    bad += why
    if drv is not None:
        listed = ids | set(d["absent"]) | set(d["hidden"])
        for i in sorted(drv - listed):
            bad.append("the driver has %s: not drawn, not absent, not hidden" % i)
        for i in sorted(ids - drv):
            bad.append("%s drawn: the driver has none" % i)
        for i in sorted((set(d["absent"]) | set(d["hidden"])) - drv):
            bad.append("%s said absent or hidden: the driver has none anyway" % i)
    for i in sorted(ids & (set(d["absent"]) | set(d["hidden"]))):
        bad.append("%s drawn and said absent or hidden" % i)
    for i in d["guess"]:
        if i not in ids:
            bad.append("guess: %s is not drawn" % i)
    grouped = []
    for name, gids, _, line in d["groups"]:
        for i in gids:
            if i not in ids:
                bad.append("group %s (line %d): %s is not drawn" % (name, line, i))
            if i in grouped:
                bad.append("group %s (line %d): %s in two groups" % (name, line, i))
            grouped.append(i)
    w, h, r = d["body"]
    if r * 2 > min(w, h):
        bad.append("body: the corners' radius more than half a side")
    ctl = d["controls"]
    for c in ctl:
        name = c[0] if c[0] != "-" else c[1]
        if c[1] == "shoulder":
            # on the top edge (its bottom 0..1 mm into the body), or behind
            # one that is (a pad's L2 over its L1: its bottom within 1 mm of
            # that one's top), within the body's width
            x1, y1, x2, y2 = rect(c)
            on_edge = y1 < 0 < y2 + 1e-6 and y2 <= 1.0
            behind = any(o is not c and o[1] == "shoulder" and rect(o)[0] < x2 and x1 < rect(o)[2] and
                         0 <= rect(o)[1] - y2 <= 1.0 and rect(o)[1] < 0 < rect(o)[3] for o in ctl)
            if not ((on_edge or behind) and x1 >= 0 and x2 <= w):
                bad.append("%s: a shoulder on the top edge (its bottom 0..1 mm into the body, or on another "
                           "shoulder's top), within its width" % name)
        elif not inside_body(d, c):
            bad.append("%s (line %d): out of the body" % (name, c[7]))
    for i, a in enumerate(ctl):
        for b in ctl[i + 1:]:
            if overlap(a, b):
                bad.append("%s and %s overlap" % (a[0] if a[0] != "-" else a[1], b[0] if b[0] != "-" else b[1]))
    if "frame" in d:
        fx, fy, fw, fh, fr = d["frame"]
        frame = ("frame", "rect", fx, fy, fw, fh, "", 0)
        if not inside_body(d, frame):
            bad.append("the frame out of the body")
        sx, sy, sw, sh, _ = d["screen"]
        if not (sx - sw / 2 >= fx - fw / 2 and sx + sw / 2 <= fx + fw / 2 and
                sy - sh / 2 >= fy - fh / 2 and sy + sh / 2 <= fy + fh / 2):
            bad.append("the screen out of its frame")
        for c in ctl:
            if c[1] != "shoulder" and overlap(c, frame):
                bad.append("%s on the screen's frame" % (c[0] if c[0] != "-" else c[1]))
    return d, bad


def main():
    top = sys.argv[1] if len(sys.argv) > 1 else DEVICES
    files = sorted(f for f in os.listdir(top) if f.endswith(".ini"))
    failed = 0
    if not files:
        print("no descriptions in %s" % top)
        return 1
    for f in files:
        d, bad = check(os.path.join(top, f))
        if bad:
            failed += 1
            for b in bad:
                print("%-10s FAIL: %s" % (f, b))
        else:
            print("%-10s ok: %s, %d controls, driver %s%s" % (f, d["name"], len(ids_of(d)), d.get("driver"),
                                                           ", guessed: " + " ".join(d["guess"]) if d["guess"] else ""))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
