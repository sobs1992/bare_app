# The setting pad_triggers through the real path: the settings file, the
# context, the view giving it to core/input (its log line), the settings
# screen's row (Settings > Games, the row under the controls hint: A the
# other value) writing the file again.
#   1. the file says swapped: swapped at the start; A: as they are, the
#      file says normal
#   2. the file says normal (as 1 left it): nothing at the start; A:
#      swapped, the file says swapped
#   3. the file says something else: as they are (nothing at the start)
# DOWNS: the categories above Games in this build. Everything in a
# directory of the test's own (HOME too: the sticks' file).
set(top "${CMAKE_CURRENT_BINARY_DIR}/pad_triggers")
file(REMOVE_RECURSE "${top}")
file(MAKE_DIRECTORY "${top}/home")
set(ENV{HOME} "${top}/home")
set(ENV{BARE_APP_CONFIG} "${top}/bare_app.conf")
set(ENV{BARE_APP_CTL} "${top}/ctl")
set(ENV{BARE_APP_NATIVE_DIRS} "${top}/none")
set(ENV{BARE_APP_NATIVE_DATA} "${top}/data")
set(ENV{BARE_APP_WINE_GAMES} "${top}/none")
set(down "")
foreach(i RANGE 1 ${DOWNS})
	string(APPEND down "down wait:200 ")
endforeach()
set(script "${top}/steps.in")
set(shell [=[
i=0; while [ ! -p "$1/ctl" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
sleep 0.5
echo "open settings" > "$1/ctl"
]=])
set(swapped "the pads' triggers swapped: L1/L2, R1/R2")
set(normal "the pads' triggers as they are")

function(run conf keys)
	file(WRITE "${top}/bare_app.conf" "${conf}")
	file(WRITE ${script} "wait:2000 ${down}right wait:200 down wait:200 ${keys}wait:500 f6:2300\n")
	execute_process(
		COMMAND ${BARE_APP} --platform pc-mem
		COMMAND sh -c "${shell}" sh "${top}"
		INPUT_FILE ${script}
		OUTPUT_QUIET
		ERROR_VARIABLE log
		RESULT_VARIABLE rc
		TIMEOUT 20)
	if(NOT rc STREQUAL "0;0" AND NOT rc EQUAL 0)
		message("${log}")
		message(FATAL_ERROR "bare_app exited with ${rc}")
	endif()
	file(READ "${top}/bare_app.conf" text)
	set(log "${log}" PARENT_SCOPE)
	set(text "${text}" PARENT_SCOPE)
endfunction()

function(fail why)
	message("${log}\n${text}")
	message(FATAL_ERROR "failed: ${why}")
endfunction()

run("pad_triggers=swapped\n" "a ")
string(FIND "${log}" "${swapped}" s1)
string(FIND "${log}" "${normal}" n1)
if(s1 EQUAL -1 OR NOT n1 GREATER s1)
	fail("1: swapped at the start, then as they are")
endif()
if(NOT text MATCHES "(^|\n)pad_triggers=normal\n")
	fail("1: the file says normal")
endif()

run("${text}" "a ")
string(FIND "${log}" "${swapped}" s2)
string(FIND "${log}" "${normal}" n2)
if(NOT n2 EQUAL -1 OR s2 EQUAL -1)
	fail("2: nothing at the start, then swapped")
endif()
if(NOT text MATCHES "(^|\n)pad_triggers=swapped\n")
	fail("2: the file says swapped")
endif()

run("pad_triggers=yes\n" "")
if(log MATCHES "the pads' triggers")
	fail("3: anything else is as they are")
endif()
