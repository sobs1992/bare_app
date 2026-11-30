#!/usr/bin/env python3
"""
bare_app_wine --tree: the game's tree as a start makes it (make_tree()),
with "writable" and "ini_set", on a game made up in a work directory of the
build (no real game, no card): the card's files never change, ini_set's file
is made anew on every start with the recipe's lines, a writable copy stays
the game's, a recipe without ini_set links the game's file again.

usage: wine_tree.py BARE_APP_WINE WORKDIR
"""
import hashlib
import os
import shutil
import subprocess
import sys

ENGINE = (b"modules path = modules\r\nfull_screen = 0\r\nscreen_x = 800\r\nscreen_y = 600\r\n"
          b";screen_x = 1024\r\nscreen_bpp = D3DFMT_X8R8G8B8\r\n")


def tree_of(wine, game, prefix, ini=None):
    env = dict(os.environ, WINEPREFIX=prefix)
    env.pop("BARE_APP_WINE_INI", None)
    if ini:
        env["BARE_APP_WINE_INI"] = ini
    r = subprocess.run([wine, "--tree", game], env=env, capture_output=True, text=True)
    return r.returncode, r.stdout.strip(), r.stderr


def digest(top):
    """{relative path: md5} of every file under top (links not followed)"""
    out = {}
    for d, dirs, files in os.walk(top):
        for f in files:
            p = os.path.join(d, f)
            out[os.path.relpath(p, top)] = hashlib.md5(open(p, "rb").read()).hexdigest()
    return out


def main():
    wine, work = sys.argv[1], os.path.abspath(sys.argv[2])
    if os.path.isdir(work):
        for d, dirs, files in os.walk(work):	# a work directory of the build only
            if any(os.path.ismount(os.path.join(d, x)) for x in dirs):
                sys.exit("%s holds a mount: not removed" % work)
        shutil.rmtree(work)
    game = os.path.join(work, "card", "corsairs")
    prefix = os.path.join(work, "wine", "prefix")
    os.makedirs(os.path.join(game, "SAVE"))
    os.makedirs(prefix)
    with open(os.path.join(game, "engine.ini"), "wb") as f:
        f.write(ENGINE)
    with open(os.path.join(game, "options"), "w") as f:
        f.write("controls=1\n")
    with open(os.path.join(game, "ENGINE.exe"), "w") as f:
        f.write("MZ")
    ini = os.path.join(game, "wine.ini")
    with open(ini, "w") as f:
        f.write("exe = ENGINE.exe\nmode = 854x480\nwritable = SAVE options\n"
                "ini_set = engine.ini screen_x=854 screen_y=480\n")
    card = digest(game)
    fails = []

    def check(cond, what):
        if not cond:
            fails.append(what)

    # no prefix named: refused, nothing made
    env = dict(os.environ)
    env.pop("WINEPREFIX", None)
    r = subprocess.run([wine, "--tree", game], env=env, capture_output=True, text=True)
    check(r.returncode == 2, "--tree without WINEPREFIX: %d" % r.returncode)

    rc, tree, err = tree_of(wine, game, prefix)
    check(rc == 0 and tree == os.path.join(work, "wine", "games", "corsairs"), "tree: %d %s %s" % (rc, tree, err))
    e = os.path.join(tree, "engine.ini")
    check(os.path.isfile(e) and not os.path.islink(e), "engine.ini a file of the tree")
    want = ENGINE.replace(b"screen_x = 800", b"screen_x = 854").replace(b"screen_y = 600", b"screen_y = 480")
    check(open(e, "rb").read() == want, "engine.ini's lines: %r" % open(e, "rb").read())
    check(os.path.islink(os.path.join(tree, "ENGINE.exe")), "the rest linked")
    check(not os.path.islink(os.path.join(tree, "options")), "writable copied")
    check(not any(n.endswith(".ini-set") for n in os.listdir(tree)), "no temporary file left")

    # the game changes its writable copy, someone the tree's engine.ini:
    # the next start keeps the first, makes the second anew
    with open(os.path.join(tree, "options"), "w") as f:
        f.write("controls=2\n")
    with open(e, "wb") as f:
        f.write(b"screen_x = 1\r\n")
    rc, tree, err = tree_of(wine, game, prefix)
    check(rc == 0 and open(e, "rb").read() == want, "made anew on the next start")
    check(open(os.path.join(tree, "options")).read() == "controls=2\n", "the game's copy kept")

    # a recipe's key no line has: said, the rest set
    lay = os.path.join(work, "merged.ini")
    with open(lay, "w") as f:
        f.write("exe = ENGINE.exe\nwritable = SAVE options\nini_set = engine.ini screen_x=640 depth=32\n")
    rc, tree, err = tree_of(wine, game, prefix, lay)
    check(b"screen_x = 640" in open(e, "rb").read() and "depth" in err, "missing key said: %s" % err)

    # ini_set gone from the recipe: the game's file linked again
    with open(lay, "w") as f:
        f.write("exe = ENGINE.exe\nwritable = SAVE options\n")
    rc, tree, err = tree_of(wine, game, prefix, lay)
    check(rc == 0 and os.path.islink(e) and os.readlink(e) == os.path.join(game, "engine.ini"),
          "without ini_set a link again")

    # ini_set alone (no writable) makes the tree too; a file deeper down
    os.makedirs(os.path.join(game, "Data"))
    with open(os.path.join(game, "Data", "cfg.ini"), "w") as f:
        f.write("w = 1\n")
    with open(lay, "w") as f:
        f.write("exe = ENGINE.exe\nini_set = Data\\cfg.ini w=2\n")
    rc, tree, err = tree_of(wine, game, prefix, lay)
    c = os.path.join(tree, "Data", "cfg.ini")
    check(rc == 0 and os.path.isdir(os.path.join(tree, "Data")) and not os.path.islink(os.path.join(tree, "Data"))
          and open(c).read() == "w = 2\n", "deeper, without writable: %d %s" % (rc, err))
    # the game without ini_set and writable: no tree, its own directory
    with open(lay, "w") as f:
        f.write("exe = ENGINE.exe\n")
    rc, tree, err = tree_of(wine, game, prefix, lay)
    check(rc == 0 and tree == game, "no tree: %s" % tree)

    # the card as it was all along (but the Data added above)
    now = digest(game)
    now.pop(os.path.join("Data", "cfg.ini"))
    check(now == card, "the card's files changed: %s" % sorted(set(now.items()) ^ set(card.items())))
    for f in fails:
        print("FAIL", f)
    if fails:
        sys.exit(1)
    shutil.rmtree(work)
    print("wine_tree: ok")


if __name__ == "__main__":
    main()
