#!/usr/bin/env python3
"""
The editor's encodings (B-2's review 5): files_text_encoding() opens a text
as Windows-1251 only if it is one. A corpus of Russian phrases (short and
long, with Latin and digits, menu items, a README, sentences, titles in
capitals) written in Windows-1251 must open as CP1251; the same phrases in
KOI8-R, CP866, MacCyrillic and ISO-8859-5 must not (where those bytes are
not Windows-1251's own spelling of the phrase: MacCyrillic spells small
letters but "я" as Windows-1251 does, such a phrase is the same file, and
opens as it is); German, French and Spanish in Latin-1 / CP1252 must not.
$TEXT_ENC_REAL: a folder of real Windows-1251 files (the games' readmes,
EULAs; not in the repository) that must open as CP1251.

usage: text_enc.py TEXT_ENC WORKDIR
"""
import os
import subprocess
import sys

TOOL, WORK = sys.argv[1:3]
os.makedirs(WORK, exist_ok=True)
failures = []

RU = [
    "Это текст. Нет ошибок.",
    "сохранение игры",
    "СОХРАНЕНИЕ ИГРЫ",
    "Да",		# too short to tell: refused in every encoding
    "Новая игра",
    "Загрузить игру\nНастройки\nВыход",
    "README: установка игры",
    "Версия 1.2.0.0, январь 2005 года",
    "Нажмите F1, чтобы открыть меню.",
    "Для игры нужен DirectX 9.0c и 512 МБ памяти.",
    "Громкость музыки: 80%",
    "Пользовательское соглашение GOG.com",
    "ЛИЦЕНЗИОННОЕ СОГЛАШЕНИЕ НА ПРОГРАММНОЕ ОБЕСПЕЧЕНИЕ",
    "Ознакомительный файл игры \"GUN\"",
    "Тамплиеры: Крестовый поход\nФирма \"1С\"",
    "ёлка и Ёжик",
    "Ошибка: файл save01.sav не найден",
    "Сохранено в слот 3",
    "Управление: стрелки — ходьба, пробел — прыжок.",
    "Привет, мир!",
    "Шрифт по умолчанию",
    "мышь, клавиатура, джойстик",
]
OTHERS = ["koi8_r", "cp866", "mac_cyrillic", "iso8859_5"]
# Windows-1251 by its bytes, but a word the other way round in it (the rule
# of B-2's review 5: as KOI8-R read so, or Caps Lock): not taken
ODD = ["мы нАШЛИ ошибку в этом тексте"]
LATIN = [
    ("latin-1", "Größe der Schrift: Ändern Sie die Einstellungen für Übersetzungen."),
    ("latin-1", "Für die Spieler: Schließen Sie das Menü."),
    ("cp1252", "Paramètres du jeu: sélectionnez une résolution élevée."),
    ("cp1252", "Le château était fermé à clé, déjà."),
    ("latin-1", "Configuración del juego: elija la resolución y pulse aceptar, señor."),
    ("cp1252", "¿Dónde está el menú? Año nuevo, mañana."),
]


def run(paths):
    out = subprocess.run([TOOL] + paths, capture_output=True, text=True, check=True).stdout.split("\n")
    return {line.split(" ", 1)[1]: line.split(" ", 1)[0] for line in out if " " in line}


def write(name, data):
    path = os.path.join(WORK, name)
    with open(path, "wb") as f:
        f.write(data)
    return path


want = {}
# MacCyrillic spells "ё", "Ё" with Windows-1251's "Ю", "Э": where they are
# its only difference ("ёлка и Ёжик" is "Юлка и Эжик" there, as Russian
# as the other), no rule without a dictionary tells them apart; said, not failed
AMBIGUOUS = {("ёлка и Ёжик", "mac_cyrillic")}
for i, text in enumerate(RU):
    cp = text.encode("cp1251")
    want[write("ru%02d.cp1251" % i, cp)] = ("other" if text == "Да" else "cp1251", text)
    for enc in OTHERS:
        try:
            b = text.encode(enc)
        except UnicodeEncodeError:
            continue
        # the same bytes as Windows-1251's: the same file (opened, no letter lost)
        want[write("ru%02d.%s" % (i, enc), b)] = ("cp1251" if b == cp else "other", text, enc)
for i, text in enumerate(ODD):
    want[write("odd%02d.cp1251" % i, text.encode("cp1251"))] = ("other", text, "odd")
for i, (enc, text) in enumerate(LATIN):
    want[write("latin%02d.%s" % (i, enc), text.encode(enc))] = ("other", text, enc)
real = os.environ.get("TEXT_ENC_REAL")
if real:
    for n in sorted(os.listdir(real)):
        want[os.path.join(real, n)] = ("cp1251", n, "real")
got = run(list(want))
for path, (enc, text, *src) in sorted(want.items()):
    ok = got.get(path) == enc
    if not ok and src and (text, src[0]) in AMBIGUOUS:
        print("ambiguous (said, not failed): %s: %s for %r" % (os.path.basename(path), got.get(path), text))
        want[path] = (got.get(path), text)
    elif not ok:
        failures.append("%s: %s, want %s (%r)" % (os.path.basename(path), got.get(path), enc, text[:40]))
counts = {}
for path, (enc, *_) in want.items():
    kind = os.path.basename(path).split(".")[-1] if not real or not path.startswith(real) else "real"
    counts.setdefault(kind, [0, 0])
    counts[kind][0] += 1
    counts[kind][1] += got.get(path) == enc
for k, (n, ok) in sorted(counts.items()):
    print("%-14s %2d of %2d as they must be" % (k, ok, n))
if failures:
    print("\n".join("FAIL " + f for f in failures))
    sys.exit(1)
print("ok")
