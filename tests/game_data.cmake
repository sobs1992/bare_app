# A game's data on its options screen (screens/options.c, game_storage()):
# a copy of the fake game of its own (a game.ini and a file, a data
# directory with a saved game), Y on its tile opens its options, which
# count both. "Delete saved games and settings", then "Delete" in the
# dialog, deletes the data directory and leaves the game; "Delete the
# game" deletes the game's directory, leaves its data and goes home.
set(top "${CMAKE_CURRENT_BINARY_DIR}/game_data")
set(games "${top}/games")
set(data "${top}/data")
set(script "${top}/steps.in")
file(REMOVE_RECURSE "${top}")
file(MAKE_DIRECTORY "${games}/fake" "${data}/fake")
file(READ "${GAMES_DIR}/fake/game.ini" ini)
file(WRITE "${games}/fake/game.ini" "${ini}")
string(REPEAT "x" 100000 big)
file(WRITE "${games}/fake/level.dat" "${big}")

function(fill_data)
	file(MAKE_DIRECTORY "${data}/fake/save")
	file(WRITE "${data}/fake/save/1.sav" "saved")
endfunction()
fill_data()

set(ENV{BARE_APP_NATIVE_DIRS} "${games}")
set(ENV{BARE_APP_NATIVE_DATA} "${data}")
set(ENV{BARE_APP_WINE_GAMES} "${top}/none")
set(ENV{BARE_APP_CONFIG} "${top}/bare_app.conf")
file(WRITE "${top}/bare_app.conf" "")

function(run steps)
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
	set(out "${log}" PARENT_SCOPE)
endfunction()

# Y: the options (the controls first, then the frame limit); Down, Down:
# "Delete saved games and settings"; A, Down (the dialog's Delete), A
run("wait:500 y wait:900 down wait:300 down wait:300 a wait:500 down wait:200 a wait:1500 b wait:300 f6:2300")
if(NOT out MATCHES "files: size: 1 sources -> " OR NOT out MATCHES "files: delete: 1 sources -> ")
	message("${out}")
	message(FATAL_ERROR "the options did not count and delete")
endif()
if(EXISTS "${data}/fake")
	message("${out}")
	message(FATAL_ERROR "the saved games are still there")
endif()
if(NOT EXISTS "${games}/fake/level.dat")
	message(FATAL_ERROR "deleting the saved games took the game")
endif()

# Down x3: "Delete the game"; A, Down, A
fill_data()
run("wait:500 y wait:900 down wait:300 down wait:300 down wait:300 a wait:500 down wait:200 a wait:1500 f6:2300")
if(EXISTS "${games}/fake")
	message("${out}")
	message(FATAL_ERROR "the game is still there")
endif()
if(NOT EXISTS "${data}/fake/save/1.sav")
	message(FATAL_ERROR "deleting the game took its saved games")
endif()
message("game_data: saved games deleted, the game deleted, each without the other")
