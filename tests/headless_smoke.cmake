# Runs bare_app with the headless backend and a scripted gamepad:
# A opens the input test, B goes back, holding F5 shows the system monitor
# and holding it again hides it, a tap on F6 does not quit (it is the quick
# menu, which this backend has not got), let go after 1 s neither (it warns
# after 0.5 s, for the 1.5 s left, and takes the warning back), holding it
# does.
set(script "${CMAKE_CURRENT_BINARY_DIR}/headless_smoke.in")
file(WRITE ${script} "wait:300 a wait:300 b wait:300 f5:800 wait:1700 f5:800 wait:300 f6 wait:300 "
		     "f6:1000 wait:300 f6:2300\n")
execute_process(
	COMMAND ${BARE_APP} --platform pc-mem --backend headless
	INPUT_FILE ${script}
	ERROR_VARIABLE log
	RESULT_VARIABLE rc
	TIMEOUT 10)
message("${log}")
if(NOT rc EQUAL 0)
	message(FATAL_ERROR "bare_app exited with ${rc}")
endif()
foreach(want "screen 1 \\(depth 2\\)" "screen 0 \\(depth 1\\)" "sysmon: shown, sample 1, cpu -1%"
	    "sysmon: shown, sample [2-9], cpu [0-9]+%" "sysmon: hidden" "notify 8 \\(1500\\)"
	    "notify 8 \\(0\\)" "quit requested" "bye")
	if(NOT log MATCHES "${want}")
		message(FATAL_ERROR "missing in the log: ${want}")
	endif()
endforeach()

# The power key: let go after 1 s cancels (a hint after 0.5 s for the 1 s
# left, taken back); held 1.5 s the power menu comes, A in it turns off (on
# the PC: quitting), the screen dark first
file(WRITE ${script} "wait:300 power:1000 wait:500 power:1800 wait:300 a wait:500\n")
execute_process(
	COMMAND ${BARE_APP} --platform pc-mem --backend headless
	INPUT_FILE ${script}
	ERROR_VARIABLE log
	RESULT_VARIABLE rc
	TIMEOUT 10)
message("${log}")
if(NOT rc EQUAL 0)
	message(FATAL_ERROR "bare_app exited with ${rc}")
endif()
foreach(want "notify 9 \\(1000\\).*notify 9 \\(0\\).*notify 9 \\(1000\\).*notify 9 \\(0\\).*power menu shown.*power menu: turn off.*cannot switch the screen off.*quit requested")
	if(NOT log MATCHES "${want}")
		message(FATAL_ERROR "missing in the log: ${want}")
	endif()
endforeach()
if(log MATCHES "power menu shown.*power menu shown")
	message(FATAL_ERROR "the power menu came twice")
endif()

# The lock screen: a tap of the power key turns the screen off, the next
# brings it back locked; three presses of one button in a row unlock it
# (B, then A three times: the A count starts over), nothing of them reaches
# the screen (no key logged while locked); then held F6 quits
file(WRITE ${script} "wait:300 power wait:600 power wait:600 b wait:200 a wait:200 a wait:200 a "
		     "wait:400 f6:2300\n")
execute_process(
	COMMAND ${BARE_APP} --platform pc-mem --backend headless
	INPUT_FILE ${script}
	ERROR_VARIABLE log
	RESULT_VARIABLE rc
	TIMEOUT 10)
message("${log}")
if(NOT rc EQUAL 0)
	message(FATAL_ERROR "bare_app exited with ${rc}")
endif()
foreach(want "locked.*lock 0.*lock 1.*lock 1.*lock 2.*lock off.*unlocked.*quit requested")
	if(NOT log MATCHES "${want}")
		message(FATAL_ERROR "missing in the log: ${want}")
	endif()
endforeach()
if(log MATCHES "lock 0.*key .*unlocked")
	message(FATAL_ERROR "a press reached the screen while locked")
endif()
