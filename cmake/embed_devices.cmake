# The devices' descriptions (src/gui/devices/*.ini) into the program: OUT
# a C file with each one's name (the file's, without .ini) and text, as
# widgets/padmap.c reads them (struct ui_device_text, NULL-ended); FILES
# the descriptions, "|"-separated (one argument). Run with cmake -P.
set(body "/* made by cmake/embed_devices.cmake from src/gui/devices: do not edit */\n")
string(APPEND body "#include <stddef.h>\n\nstruct ui_device_text { const char *name, *text; };\n\n")
set(table "")
set(i 0)
string(REPLACE "|" ";" FILES "${FILES}")
foreach(f ${FILES})
	get_filename_component(name "${f}" NAME_WE)
	file(READ "${f}" hex HEX)
	string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," hex "${hex}")
	string(APPEND body "static const unsigned char text_${i}[] = { ${hex} 0 };\n")
	string(APPEND table "\t{ \"${name}\", (const char *)text_${i} },\n")
	math(EXPR i "${i} + 1")
endforeach()
string(APPEND body "\nconst struct ui_device_text ui_device_texts[] = {\n${table}\t{ NULL, NULL },\n};\n")
file(WRITE "${OUT}.tmp" "${body}")
# written only when it changed: nothing built again otherwise
execute_process(COMMAND ${CMAKE_COMMAND} -E copy_if_different "${OUT}.tmp" "${OUT}")
file(REMOVE "${OUT}.tmp")
