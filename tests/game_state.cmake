# <run>/state.json through bare_app itself (pc-mem): the fake game started
# from its tile runs ~3.5 s (60 frames a second), then B ends it. A shell
# beside bare_app (the second command of the pipe) keeps what the file said
# while the game ran and once it had ended:
#   - while it runs: "running": "fake", its pid, frames a second > 0, the
#     time of the file renewed every second;
#   - after its end: "running": null;
#   - "audio": the sink heard now and its volume.
# Everything in this test's directory: no /run, /games or /data of the PC.
set(top "${CMAKE_CURRENT_BINARY_DIR}/game_state")
file(REMOVE_RECURSE "${top}")
file(MAKE_DIRECTORY "${top}/games/fake" "${top}/data" "${top}/run")
file(READ "${GAMES_DIR}/fake/game.ini" ini)
file(WRITE "${top}/games/fake/game.ini" "${ini}")
file(WRITE "${top}/bare_app.conf" "")

set(ENV{BARE_APP_NATIVE_DIRS} "${top}/games")
set(ENV{BARE_APP_NATIVE_DATA} "${top}/data")
set(ENV{BARE_APP_WINE_GAMES} "${top}/games")
set(ENV{BARE_APP_RECIPES} "${top}/games/recipes")
set(ENV{BARE_APP_RUN} "${top}/run")
set(ENV{BARE_APP_CTL} "${top}/ctl")
set(ENV{BARE_APP_CONFIG} "${top}/bare_app.conf")
set(ENV{BARE_APP_BACKUP} "/bin/true")
set(script "${top}/steps.in")
file(WRITE ${script} "wait:500 a wait:3500 b wait:3000 f6:2300\n")
set(shell [=[
t=$1
i=0
while ! grep -q '"running": "fake"' "$t/run/state.json" 2>/dev/null && [ $i -lt 60 ]; do
	sleep 0.1; i=$((i+1))
done
sleep 1.2
cp "$t/run/state.json" "$t/snap1.json"
sleep 1.1
cp "$t/run/state.json" "$t/snap2.json"
i=0
while ! grep -q '"running": null' "$t/run/state.json" 2>/dev/null && [ $i -lt 60 ]; do
	sleep 0.1; i=$((i+1))
done
cp "$t/run/state.json" "$t/snap3.json"
ls "$t/run" > "$t/snap3.txt"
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
want(snap1.json "^\\{\"running\": \"fake\", \"pid\": [1-9][0-9]*, \"minimized\": false, \"fps\": [1-9][0-9]*\\.[0-9]")
want(snap1.json "\"cpu_pct\": [0-9]+, \"cpu_total\": [0-9]+")
want(snap1.json "\"mem_mb\": [0-9]+")
want(snap1.json "\"time\": [0-9]+\\}\n$")
# the stream's state too (it does not run here); the fake game's sound is
# not in it: no loopback on the PC (sound false)
want(snap1.json "\"stream\": \\{\"running\": false, \"viewers\": 0, \"kbps\": 0, \"sound\": false\\}, \"time\"")
want(snap3.json "^\\{\"running\": null, \"pid\": 0")
# where the sound is heard and its volume (ctl_audio): the simulator's
# mixer on the speaker at 60 (no volume in the settings file)
want(snap1.json "\"audio\": \\{\"sink\": \"speaker\", \"volume\": 60\\}, \"stream\"")
want(snap3.json "\"stream\": \\{\"running\": false, \"viewers\": 0, \"kbps\": 0, \"sound\": false\\}")
# renewed while it ran: another time a second later
file(READ "${top}/snap1.json" s1)
file(READ "${top}/snap2.json" s2)
string(REGEX MATCH "\"time\": [0-9]+" t1 "${s1}")
string(REGEX MATCH "\"time\": [0-9]+" t2 "${s2}")
if(t1 STREQUAL t2)
	message(FATAL_ERROR "state.json not renewed: ${t1} both times")
endif()
# no temporary left
file(READ "${top}/snap3.txt" names)
if(names MATCHES "tmp")
	message(FATAL_ERROR "a temporary left in the run directory: ${names}")
endif()
message("game_state: state.json while the game runs and after its end")
