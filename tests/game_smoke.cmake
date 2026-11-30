# Runs bare_app (pc-mem, LVGL) with tests/fake_game.c as the only game of
# a game.ini: starts it from the menu (the first tile: Half-Life and Doom of
# pc_defconfig have no files here, so the menu leaves them out), presses A in it, minimises it (F5)
# and brings it back, ends it with B (status 0, back to the menu), starts
# it again, now the first tile (the game played last comes first), and
# ends it with X (status 3, the screen says so), quits.
set(script "${CMAKE_CURRENT_BINARY_DIR}/game_smoke.in")
file(WRITE ${script} "wait:500 a wait:700 a wait:300 f5 wait:500 f5 wait:500 b wait:700 "
		     "a wait:700 x wait:700 b wait:300 f6:2300\n")
set(ENV{BARE_APP_NATIVE_DIRS} "${GAMES_DIR}")
set(ENV{BARE_APP_NATIVE_DATA} "${CMAKE_CURRENT_BINARY_DIR}/game_smoke_data")
set(ENV{BARE_APP_WINE_GAMES} "${CMAKE_CURRENT_BINARY_DIR}/game_smoke_none")
execute_process(
	COMMAND ${BARE_APP} --platform pc-mem
	INPUT_FILE ${script}
	ERROR_VARIABLE log
	RESULT_VARIABLE rc
	TIMEOUT 20)
message("${log}")
if(NOT rc EQUAL 0)
	message(FATAL_ERROR "bare_app exited with ${rc}")
endif()
foreach(want "fake: started, frames 480x320" "view: game native, entry 0" "fake: button 4 down"
	    "game: paused" "game: resumed" "fake: button 5 down" "exit status 0"
	    "native \\(Fake game\\): [1-9][0-9]* frames shown" "fake: button 6 down" "exit status 3" "bye")
	if(NOT log MATCHES "${want}")
		message(FATAL_ERROR "missing in the log: ${want}")
	endif()
endforeach()

# The quick menu over the game (a tap of F6): the game's sticks are let go,
# it is told the menu came (GAME_MSG_MENU: bare_app_wine's magnifier goes),
# A and Down go to the menu, not to the game; B closes it (on its release:
# the game does not get it either), then X reaches the game again (status 3)
file(WRITE ${script} "wait:500 a wait:700 f6 wait:300 a wait:100 down wait:100 b wait:300 x wait:700 "
		     "b wait:300 f6:2300\n")
execute_process(
	COMMAND ${BARE_APP} --platform pc-mem
	INPUT_FILE ${script}
	ERROR_VARIABLE log
	RESULT_VARIABLE rc
	TIMEOUT 20)
message("${log}")
if(NOT rc EQUAL 0)
	message(FATAL_ERROR "bare_app exited with ${rc}")
endif()
foreach(want "fake: axis 0 0" "fake: axis 3 0" "fake: menu" "fake: button 6 down" "exit status 3" "bye")
	if(NOT log MATCHES "${want}")
		message(FATAL_ERROR "missing in the log: ${want}")
	endif()
endforeach()
foreach(unwanted "fake: button 4 down" "fake: button 5 down" "fake: button 1 down")
	if(log MATCHES "${unwanted}")
		message(FATAL_ERROR "the game got what the quick menu had: ${unwanted}")
	endif()
endforeach()

# A stick's sensitivity for the game (controls.<game_key()> lsens, rsens),
# through the game's screen: the same pushes, once with the game's controls
# at the default and once with the left stick at 50 %, the right one at
# 200 % and its Y inverted; the game gets the left stick's push halved, the
# right one's doubled (still inside the edge), its Y the other way round.
function(game_key out text)	# games.c game_key(): FNV-1a, 8 hex digits
	set(h 2166136261)
	string(LENGTH "${text}" n)
	math(EXPR last "${n} - 1")
	foreach(i RANGE ${last})
		string(SUBSTRING "${text}" ${i} 1 ch)
		string(HEX "${ch}" hx)
		math(EXPR h "((${h} ^ 0x${hx}) * 16777619) & 0xffffffff")
	endforeach()
	math(EXPR h "${h} | 0x100000000" OUTPUT_FORMAT HEXADECIMAL)	# 0x1 then 8 digits
	string(SUBSTRING "${h}" 3 8 h)
	string(TOLOWER "${h}" h)
	set(${out} ${h} PARENT_SCOPE)
endfunction()
game_key(key "native/Fake game")
# what the game got last of each axis
function(last_axes out log)
	set(v "")
	foreach(a 0 1 2 3)
		string(REGEX MATCHALL "fake: axis ${a} -?[0-9]+" all "${log}")
		list(POP_BACK all last)
		string(REGEX REPLACE ".* " "" last "${last}")
		list(APPEND v "${last}")
	endforeach()
	set(${out} "${v}" PARENT_SCOPE)
endfunction()
file(WRITE ${script} "wait:500 a wait:700 lx=0.6 wait:100 rx=0.3 wait:100 ry=0.4 wait:300 "
		     "b wait:300 f6:2300\n")
set(conf "${CMAKE_CURRENT_BINARY_DIR}/game_smoke_sens.conf")
foreach(run default sens)
	if(run STREQUAL "sens")
		file(WRITE ${conf} "controls.${key}=ry=invert,lsens=50,rsens=200\n")
	else()
		file(WRITE ${conf} "")
	endif()
	set(ENV{BARE_APP_CONFIG} "${conf}")
	execute_process(
		COMMAND ${BARE_APP} --platform pc-mem
		INPUT_FILE ${script}
		ERROR_VARIABLE log
		RESULT_VARIABLE rc
		TIMEOUT 20)
	if(NOT rc EQUAL 0 OR NOT log MATCHES "exit status 0")
		message("${log}")
		message(FATAL_ERROR "bare_app exited with ${rc}")
	endif()
	last_axes(${run} "${log}")
endforeach()
unset(ENV{BARE_APP_CONFIG})
message("stick sensitivity: default ${default}, lsens=50 rsens=200 ry=invert ${sens}")
list(GET default 0 lx)
list(GET default 2 rx)
list(GET default 3 ry)
if(NOT lx GREATER 1000 OR NOT rx GREATER 1000 OR NOT ry GREATER 1000)
	message(FATAL_ERROR "the pushes did not reach the game: ${default}")
endif()
math(EXPR want_lx "${lx} / 2")
math(EXPR want_rx "${rx} * 2")
math(EXPR want_ry "-${ry} * 2")
foreach(pair "0;${want_lx}" "2;${want_rx}" "3;${want_ry}")
	list(GET pair 0 a)
	list(GET pair 1 want)
	list(GET sens ${a} got)
	math(EXPR diff "${got} - ${want}")
	if(diff GREATER 2 OR diff LESS -2)
		message(FATAL_ERROR "axis ${a}: the game got ${got}, not ${want} (default ${default})")
	endif()
endforeach()
