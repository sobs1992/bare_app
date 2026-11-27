# The launch logs of games (games/game_log.h) with tests/fake_game.c as the
# only game, each launch a run of bare_app (pc-mem) with BARE_APP_GAME_LOGS
# set: the game ends by itself with status 3 (X), prints more than a log
# keeps (L1) and ends with 0 (B), crashes (R1), and is ended by bare_app
# (the quit combo held). Then <logs>/fake/ has 1.log .. 3.log of the last
# three, each with its head, the game's lines with their times and its foot.
# Then the game's screen after a launch that failed (games/game_errors.h,
# data/errors.ini): a crash that Wine ends with 0 (Select) fails by its
# rule, X shows the log and hides it again, B goes home; a crash (R1), then
# A starts the game again from that screen; a game that ends with 0 and
# says nothing of a crash does not fail; Y there runs the report command
# for the game. A library Wine did not find (Up): A has the platform's
# game-install (BARE_APP_GAME_INSTALL) heal it, then starts the game again;
# a heal that fails starts nothing, the next A only starts the game.
set(logs "${CMAKE_CURRENT_BINARY_DIR}/game_log_logs")
set(dir "${logs}/fake")
file(REMOVE_RECURSE "${logs}")
set(script "${CMAKE_CURRENT_BINARY_DIR}/game_log.in")
set(ENV{BARE_APP_NATIVE_DIRS} "${GAMES_DIR}")
set(ENV{BARE_APP_NATIVE_DATA} "${CMAKE_CURRENT_BINARY_DIR}/game_log_data")
set(ENV{BARE_APP_WINE_GAMES} "${CMAKE_CURRENT_BINARY_DIR}/game_log_none")
set(ENV{BARE_APP_GAME_LOGS} "${logs}")
set(ENV{BARE_APP_ERRORS} "${ERRORS}")
set(ENV{BARE_APP_CONFIG} "${CMAKE_CURRENT_BINARY_DIR}/game_log.conf")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/game_log.conf" "")

function(launch steps)
	set(out "" PARENT_SCOPE)
	file(WRITE ${script} "${steps}\n")
	execute_process(
		COMMAND ${BARE_APP} --platform pc-mem
		INPUT_FILE ${script}
		ERROR_VARIABLE log
		RESULT_VARIABLE rc
		TIMEOUT 20)
	if(NOT rc EQUAL 0)
		message("${log}")
		message(FATAL_ERROR "bare_app exited with ${rc}")
	endif()
	if(log MATCHES "fake: started")
		message("${log}")
		message(FATAL_ERROR "the game printed to bare_app's stderr, not to its log")
	endif()
	if(NOT log MATCHES "the game's log: ${dir}/1.log")
		message("${log}")
		message(FATAL_ERROR "bare_app did not say where the log is")
	endif()
	set(out "${log}" PARENT_SCOPE)
endfunction()

function(expect file)
	file(READ "${file}" text)
	foreach(want ${ARGN})
		if(NOT text MATCHES "${want}")
			message("${text}")
			message(FATAL_ERROR "missing in ${file}: ${want}")
		endif()
	endforeach()
endfunction()

set(head "bare_app: a launch of a game" "game:     Fake game \\(fake, [0-9a-f]+\\)"
	 "program:  .*fake_game" "--- what the game printed ---"
	 "\n\\[    0\\.[0-9][0-9][0-9]\\] fake: started, frames 480x320\n"
	 "--- the end ---" "ended:    .*, after 0:0[0-9]\\.[0-9]\n"
	 "--- what the kernel said meanwhile ---")

# 1: X, exit status 3 (the screen says so; B back to the menu)
launch("wait:500 a wait:700 x wait:700 b wait:300 f6:2300")
expect("${dir}/1.log" ${head} "fake: button 6 down\n" "how:      exit status 3\n")

# 2: 400 KB of lines, then B: the head and the tail kept, the middle not
launch("wait:500 a wait:700 l1 wait:700 b wait:700 f6:2300")
expect("${dir}/1.log" ${head} "fake: line 0000 " "fake: line 1999 "
       "\n\\[\\.\\.\\. [0-9]+ bytes left out \\.\\.\\.\\]\n\\[ *[0-9]+\\.[0-9]+\\] fake: line [0-9]+ "
       "how:      exit status 0\n")
file(SIZE "${dir}/1.log" size)
if(size GREATER 270000 OR size LESS 260000)
	message(FATAL_ERROR "1.log of 400 KB of lines is ${size} bytes, not the head and the tail")
endif()
expect("${dir}/2.log" "how:      exit status 3\n")

# 3: a crash
launch("wait:500 a wait:700 r1 wait:700 b wait:300 f6:2300")
expect("${dir}/1.log" ${head} "how:      signal 11 \\(Segmentation fault\\)")
expect("${dir}/2.log" "fake: line 1999 ")
expect("${dir}/3.log" "how:      exit status 3\n")

# 4: the player closes the game (the quick menu's "Close the game": F6, the
# rows round to Power then Close, A; home asks, Down to Close, A): bare_app
# ends it (holding F6 over it does nothing: invariant 13)
set(close "f6:100 wait:600 up wait:250 up wait:250 a wait:1500 down wait:300 a wait:1500 ")
launch("wait:500 a wait:700 f6:2300 wait:300 ${close}f6:2300")
expect("${dir}/1.log" ${head} "how:      stopped by bare_app \\(the player quit\\)")
expect("${dir}/2.log" "how:      signal 11")
expect("${dir}/3.log" "fake: line 1999 ")
if(EXISTS "${dir}/4.log")
	message(FATAL_ERROR "4.log: more than three launches kept")
endif()
if(out MATCHES "the launch failed")
	message("${out}")
	message(FATAL_ERROR "the player's quit counted as a launch that failed")
endif()
message("game_log: 4 launches, 3 logs kept")

# 5: Wine's words of a crash, exit 0: failed by its rule; X, X, B home
launch("wait:500 a wait:700 select wait:700 x wait:300 x wait:300 b wait:500 f6:2300")
if(NOT out MATCHES "the launch failed: exit status, rule wine-crash, log ${dir}/1.log")
	message("${out}")
	message(FATAL_ERROR "a crash Wine ends with 0 did not fail by its rule")
endif()
expect("${dir}/1.log" "wine: Unhandled page fault" "how:      exit status 0\n")

# 6: a crash, then A on its screen: the game starts again, then B ends it
launch("wait:500 a wait:700 r1 wait:700 a wait:900 b wait:700 f6:2300")
string(REGEX MATCHALL "view: game native, entry 0" starts "${out}")
list(LENGTH starts n)
if(NOT out MATCHES "the launch failed: signal, log ${dir}/1.log" OR NOT n EQUAL 2)
	message("${out}")
	message(FATAL_ERROR "a crash and A: ${n} starts, not 2 with the failure between them")
endif()
expect("${dir}/2.log" "how:      signal 11")
expect("${dir}/1.log" "how:      exit status 0\n")

# 6b: the game says a crash and runs on, the player closes it: nothing
# failed (the player ended it), whatever its log says
launch("wait:500 a wait:700 start wait:500 ${close}f6:2300")
if(out MATCHES "the launch failed")
	message("${out}")
	message(FATAL_ERROR "the player's quit of a game whose log says a crash counted as a failure")
endif()
expect("${dir}/1.log" "wine: Unhandled page fault" "how:      stopped by bare_app")

# 7: B, exit 0 and nothing of a crash: home, no failure
launch("wait:500 a wait:700 b wait:700 f6:2300")
if(out MATCHES "the launch failed")
	message("${out}")
	message(FATAL_ERROR "a game that quit with 0 counted as a launch that failed")
endif()
message("game_log: the failed launches' screen")

# 8: Y on that screen: the report command (BARE_APP_REPORT) gets the game's
# name, bare_app says where it put the report
set(fake_report "${CMAKE_CURRENT_BINARY_DIR}/game_log_report.sh")
file(WRITE "${fake_report}" "#!/bin/sh\necho \"$@\" > ${CMAKE_CURRENT_BINARY_DIR}/game_log_report.args\n"
			    "echo /games/reports/test-$1.txt\n")
file(CHMOD "${fake_report}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
file(REMOVE "${CMAKE_CURRENT_BINARY_DIR}/game_log_report.args")
set(ENV{BARE_APP_REPORT} "${fake_report}")
launch("wait:500 a wait:700 r1 wait:700 y wait:700 b wait:300 f6:2300")
unset(ENV{BARE_APP_REPORT})
file(READ "${CMAKE_CURRENT_BINARY_DIR}/game_log_report.args" args)
if(NOT out MATCHES "report: saved: /games/reports/test-fake.txt" OR NOT args STREQUAL "fake\n")
	message("${out}")
	message(FATAL_ERROR "Y: the report command got \"${args}\"")
endif()
message("game_log: a report from that screen")

# 9: Wine did not find a library (Up): A heals it (game-install heal fake
# dll NAME), then the game starts again; B ends it
set(fake_heal "${CMAKE_CURRENT_BINARY_DIR}/game_log_heal.sh")
set(heal_args "${CMAKE_CURRENT_BINARY_DIR}/game_log_heal.args")
file(WRITE "${fake_heal}" "#!/bin/sh\necho \"$@\" >> ${heal_args}\n"
			  "[ -e ${heal_args}.fail ] && { echo \"fail need $4\"; exit 1; }\necho \"done dll $4\"\n")
file(CHMOD "${fake_heal}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
file(REMOVE "${heal_args}" "${heal_args}.fail")
set(ENV{BARE_APP_GAME_INSTALL} "${fake_heal}")
launch("wait:500 a wait:700 up wait:700 a wait:1500 b wait:700 f6:2300")
file(READ "${heal_args}" args)
string(REGEX MATCHALL "view: game native, entry 0" starts "${out}")
list(LENGTH starts n)
if(NOT out MATCHES "rule wine-missing-dll" OR NOT args STREQUAL "heal fake dll D3DX9_43.dll\n" OR NOT n EQUAL 2
   OR NOT out MATCHES "heal: fake: dll D3DX9_43.dll done: D3DX9_43.dll")
	message("${out}")
	message(FATAL_ERROR "a missing library and A: heal \"${args}\", ${n} starts (not 2)")
endif()
expect("${dir}/1.log" "how:      exit status 0\n")
expect("${dir}/2.log" "import_dll Library D3DX9_43.dll")

# 10: the heal fails: no start; the next A starts the game (no heal again)
file(REMOVE "${heal_args}")
file(WRITE "${heal_args}.fail" "")
launch("wait:500 a wait:700 up wait:700 a wait:1500 a wait:1500 b wait:700 f6:2300")
unset(ENV{BARE_APP_GAME_INSTALL})
file(READ "${heal_args}" args)
string(REGEX MATCHALL "view: game native, entry 0" starts "${out}")
list(LENGTH starts n)
if(NOT args STREQUAL "heal fake dll D3DX9_43.dll\n" OR NOT n EQUAL 2 OR NOT out MATCHES "heal: fake: dll D3DX9_43.dll failed"
   OR NOT out MATCHES "heal failed: the offer gone from the text")
	message("${out}")
	message(FATAL_ERROR "a heal that failed: heal \"${args}\", ${n} starts (not 2)")
endif()
file(REMOVE "${heal_args}.fail")
message("game_log: a missing library healed from that screen")
