# bare_app_wine --actions and --defaults (what the web service's editor
# offers and shows as a key's default): every action of the reference
# wine.ini's [keys] is listed, and the defaults are wine_defaults.h's.
execute_process(COMMAND ${WINE} --actions OUTPUT_VARIABLE actions RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
	message(FATAL_ERROR "--actions: exit ${rc}")
endif()
foreach(w "special\tnone\n" "special\tmagnify\n" "mouse\tlbutton\n" "mouse\twheeldown\n"
	  "pad\tpad_a\n" "pad\tpad_rt\n" "key\tesc\n" "key\tkp\\+\n" "key\tkp5\n" "key\tf24\n"
	  "key\tz\n" "key\t\\\\\n" "stick\tnumpad\trstick\n" "stick\tmouse\tstick,rstick,dpad\n")
	if(NOT actions MATCHES "${w}")
		message(FATAL_ERROR "--actions: no ${w} in:\n${actions}")
	endif()
endforeach()
execute_process(COMMAND ${WINE} --defaults OUTPUT_VARIABLE defaults RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
	message(FATAL_ERROR "--defaults: exit ${rc}")
endif()
foreach(w "\nmode = 800x600\n" "\nmodes = 1024x768\n" "\n\\[keys\\]\n" "\nstick = mouse\n"
	  "\nrstick = wheel\n" "\na = lbutton\n" "\nb = esc\n" "\nl2 = shift\n" "\nstick_up = up\n"
	  "\ncursor_speed = 0.8\n")
	if(NOT defaults MATCHES "${w}")
		message(FATAL_ERROR "--defaults: no ${w} in:\n${defaults}")
	endif()
endforeach()
message("wine_actions: --actions and --defaults")
