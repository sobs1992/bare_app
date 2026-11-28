#!/bin/sh
# All the UI fonts of src/gui/view/lvgl/fonts from their TTFs (tools/gen_font.py):
# Noto Sans 14, 20, 28 with every icon the interface takes from Font Awesome 4.7
# (widget.h UI_SYMBOL_*: the gamepad U+F11B, headphones U+F025, a lock U+F023,
# a pointer U+F245, a phone U+F10B, a laptop U+F109, the power menu's moon U+F186
# and quit U+F08B), and the lock screen's
# clock digits. An icon added: add it here, so that a regeneration keeps it
# (ctest "fonts" compares the repository's fonts with this script's).
#
# usage: tools/gen_fonts.sh [OUTDIR]   (default: the repository's fonts)
set -e
here=$(dirname "$0")
out=${1:-$here/../src/gui/view/lvgl/fonts}
fa=${FONT_AWESOME:-/usr/share/fonts/truetype/font-awesome/fontawesome-webfont.ttf}
icons=0xF11B,0xF025,0xF023,0xF245,0xF10B,0xF109,0xF186,0xF08B
for s in 14 20 28; do
	python3 "$here/gen_font.py" --size $s --name ui_font_$s --fallback lv_font_montserrat_$s \
		--icons "$fa:$icons" -o "$out/ui_font_$s.c"
done
python3 "$here/gen_font.py" --size 112 --name ui_font_clock --chars "0123456789:" -o "$out/ui_font_clock.c"
