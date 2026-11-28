# The recipes' layers and games.json through bare_app itself (pc-mem): a
# Windows game's wine.ini with a layer, the fake game of a game.ini; while
# bare_app runs, a shell beside it (the second command of the pipe) reads
# what it wrote, changes the layer and sends FIFO commands:
#   - at the start: games.json lists both, the layer merged (mode 1024x768);
#   - "reload pirates" after the layer changed: the effective file anew;
#   - "import-settings FILE": the fake game's controls replaced, its options
#     set, another game's and the other settings untouched;
#   - the layer deleted, "reload": the effective file gone;
#   - the fake game started and ended: "<backup> auto fake" ran.
# Everything in this test's directory: no /run, /games or /data of the PC.
set(top "${CMAKE_CURRENT_BINARY_DIR}/game_layer")
file(REMOVE_RECURSE "${top}")
file(MAKE_DIRECTORY "${top}/games/fake" "${top}/data" "${top}/run")
file(READ "${GAMES_DIR}/fake/game.ini" ini)
# hint and hint.ru of a recipe of before round 2's R10: skipped without a word
file(WRITE "${top}/games/fake/game.ini" "${ini}hint = A  jump\nhint.ru = A  прыжок\n")
file(WRITE "${top}/games/pirates/wine.ini" "name = Pirates\nexe = Pirates!.exe\nhint = A  click\nhint.ru = A  клик\nmode = 800x600\n[keys]\na = lbutton\n")
file(WRITE "${top}/games/recipes/pirates/wine.ini" "mode = 1024x768\n[keys]\na = pad_b\n")
file(WRITE "${top}/backup.sh" "#!/bin/sh\necho \"$*\" >> \"${top}/backup.calls\"\n")
file(CHMOD "${top}/backup.sh" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)

function(game_key out text)	# games.c game_key(): FNV-1a, 8 hex digits
	set(h 2166136261)
	string(LENGTH "${text}" n)
	math(EXPR last "${n} - 1")
	foreach(i RANGE ${last})
		string(SUBSTRING "${text}" ${i} 1 ch)
		string(HEX "${ch}" hx)
		math(EXPR h "((${h} ^ 0x${hx}) * 16777619) & 0xffffffff")
	endforeach()
	math(EXPR h "${h} | 0x100000000" OUTPUT_FORMAT HEXADECIMAL)
	string(SUBSTRING "${h}" 3 8 h)
	string(TOLOWER "${h}" h)
	set(${out} ${h} PARENT_SCOPE)
endfunction()
game_key(fake "native/Fake game")
file(WRITE "${top}/bare_app.conf" "controls.${fake}=ry=invert\ncontrols.0badc0de=lx=invert\ngame_hint=1\n")
file(WRITE "${top}/nogames.ini" "lang=xx\n")
file(WRITE "${top}/import.ini" "; a backup's settings\ngame=${fake}\noptions.${fake}=fps=30\nlang=xx\n")

set(ENV{BARE_APP_NATIVE_DIRS} "${top}/games")
set(ENV{BARE_APP_NATIVE_DATA} "${top}/data")
set(ENV{BARE_APP_WINE_GAMES} "${top}/games")
set(ENV{BARE_APP_RECIPES} "${top}/games/recipes")
set(ENV{BARE_APP_RUN} "${top}/run")
set(ENV{BARE_APP_CTL} "${top}/ctl")
set(ENV{BARE_APP_CONFIG} "${top}/bare_app.conf")
set(ENV{BARE_APP_BACKUP} "${top}/backup.sh")
set(script "${top}/steps.in")
# the fake game (the only tile: the Windows game has no Wine here) started
# and ended at once, then the shell's commands, then quit
file(WRITE ${script} "wait:500 a wait:700 b wait:5000 f6:2300\n")
set(shell [=[
t=$1
i=0; while [ ! -p "$t/ctl" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
sleep 2
cp "$t/run/games.json" "$t/snap1.json"; cp "$t/run/ini/pirates.ini" "$t/snap1.ini"
printf 'mode = 640x480\n' > "$t/games/recipes/pirates/wine.ini"
echo "reload pirates" > "$t/ctl"; sleep 0.5
cp "$t/run/ini/pirates.ini" "$t/snap2.ini"
echo "import-settings $t/import.ini" > "$t/ctl"; sleep 0.5
echo "import-settings $t/nogames.ini" > "$t/ctl"; sleep 0.5
ls "$t" > "$t/snap4.txt"
rm "$t/games/recipes/pirates/wine.ini"
echo "reload" > "$t/ctl"; sleep 0.5
ls "$t/run/ini" > "$t/snap3.txt"
cp "$t/run/games.json" "$t/snap3.json"
]=])
execute_process(
	COMMAND ${BARE_APP} --platform pc-mem
	COMMAND sh -c "${shell}" sh "${top}"
	INPUT_FILE ${script}
	OUTPUT_QUIET
	ERROR_VARIABLE log
	RESULT_VARIABLE rc
	TIMEOUT 30)
if(NOT rc STREQUAL "0;0" AND NOT rc EQUAL 0)
	message("${log}")
	message(FATAL_ERROR "bare_app exited with ${rc}")
endif()
function(want file what)
	if(NOT EXISTS "${top}/${file}")
		message("${log}")
		message(FATAL_ERROR "${file} was not written")
	endif()
	file(READ "${top}/${file}" text)
	if(NOT text MATCHES "${what}")
		message("${log}")
		message(FATAL_ERROR "${file}: no ${what} in:\n${text}")
	endif()
endfunction()
function(unwanted file what)
	file(READ "${top}/${file}" text)
	if(text MATCHES "${what}")
		message("${log}")
		message(FATAL_ERROR "${file}: ${what} in:\n${text}")
	endif()
endfunction()
want(snap1.json "\"folder\": \"pirates\", \"name\": \"Pirates\", \"kind\": \"wine\"")
want(snap1.json "\"folder\": \"fake\", \"name\": \"Fake game\", \"kind\": \"native\", \"key\": \"${fake}\"")
want(snap1.json "\"has_layer\": true, \"layer\": \"applied\"")
want(snap1.json "\"pid\": [0-9]+, \"running\": null")
want(snap1.ini "^; merged by bare_app from ")
want(snap1.ini "\nmode = 1024x768\n")
want(snap1.ini "\n\\[keys\\]\na = pad_b\n")
want(snap2.ini "\nmode = 640x480\n")
want(snap2.ini "\n\\[keys\\]\na = lbutton\n")
unwanted(snap3.txt "pirates.ini")
unwanted(snap3.json "\"has_layer\": true")
# the import file taken (renamed .taken), then removed once the settings are in
unwanted(snap4.txt "import.ini")
# a file that names no games: renamed .bad, nothing changed
want(snap4.txt "nogames.ini.bad")
want(backup.calls "^auto fake\n")
# the settings file after bare_app ended: the fake game's controls gone, its
# options from the file; the other game's controls as they were, and
# game_hint (a setting of before round 2's R10, read by nobody now) kept as
# it was, without a word in the log; nothing of "lang=xx"
want(bare_app.conf "options.${fake}=fps=30")
want(bare_app.conf "controls.0badc0de=lx=invert")
want(bare_app.conf "game_hint=1")
unwanted(bare_app.conf "controls.${fake}=")
unwanted(bare_app.conf "lang=xx")
if(log MATCHES "game_hint|unknown key \"hint")
	message("${log}")
	message(FATAL_ERROR "game_hint or hint said in the log: they are read by nobody (round 2's R10)")
endif()
foreach(w "ctl: reload pirates" "settings: import .*: 1 games, 1 settings")
	if(NOT log MATCHES "${w}")
		message("${log}")
		message(FATAL_ERROR "missing in the log: ${w}")
	endif()
endforeach()
message("game_layer: games.json, layer merged, reload, import-settings, backup after the game")
