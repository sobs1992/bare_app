# The launch logs of games (games/game_log.h) with tests/fake_game.c as the
# only game, each launch a run of bare_app (pc-mem) with BARE_APP_GAME_LOGS
# set: the game ends by itself with status 3 (X), prints more than a log
# keeps (L1) and ends with 0 (B), crashes (R1), and is ended by bare_app
# (the quit combo held). Then <logs>/fake/ has 1.log .. 3.log of the last
# three, each with its head, the game's lines with their times and its foot.
set(logs "${CMAKE_CURRENT_BINARY_DIR}/game_log_logs")
set(dir "${logs}/fake")
file(REMOVE_RECURSE "${logs}")
set(script "${CMAKE_CURRENT_BINARY_DIR}/game_log.in")
set(ENV{BARE_APP_NATIVE_DIRS} "${GAMES_DIR}")
set(ENV{BARE_APP_NATIVE_DATA} "${CMAKE_CURRENT_BINARY_DIR}/game_log_data")
set(ENV{BARE_APP_WINE_GAMES} "${CMAKE_CURRENT_BINARY_DIR}/game_log_none")
set(ENV{BARE_APP_GAME_LOGS} "${logs}")
set(ENV{BARE_APP_CONFIG} "${CMAKE_CURRENT_BINARY_DIR}/game_log.conf")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/game_log.conf" "")

function(launch steps)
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

# 4: the quit combo held over the game: bare_app ends it
launch("wait:500 a wait:700 f6:2300 wait:700 f6:2300")
expect("${dir}/1.log" ${head} "how:      stopped by bare_app \\(the player quit\\)")
expect("${dir}/2.log" "how:      signal 11")
expect("${dir}/3.log" "fake: line 1999 ")
if(EXISTS "${dir}/4.log")
	message(FATAL_ERROR "4.log: more than three launches kept")
endif()
message("game_log: 4 launches, 3 logs kept")
