cmake_minimum_required(VERSION 3.16)
# LVGL's build enables C++ and ASM for its optional parts
project(bare_app C CXX ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

# What goes into the binary: Kconfig (make menuconfig, configs/*_defconfig)
include(cmake/kconfig.cmake)

if(NOT CONFIG_VIEW_LVGL AND NOT CONFIG_VIEW_HEADLESS)
	message(FATAL_ERROR "bare_app: enable at least one view backend (VIEW_LVGL, VIEW_HEADLESS)")
endif()
if(NOT CONFIG_PLATFORM_OGA AND NOT CONFIG_PLATFORM_OGU AND NOT CONFIG_PLATFORM_PC)
	message(FATAL_ERROR "bare_app: enable at least one platform")
endif()

set(WARN -Wall -Wextra -Wno-unused-parameter)
add_compile_options(-ffunction-sections -fdata-sections)

find_package(Threads REQUIRED)
if(CONFIG_DISPLAY_SDL)
	find_package(PkgConfig REQUIRED)
	pkg_check_modules(SDL2 IMPORTED_TARGET sdl2)
	if(NOT SDL2_FOUND)
		message(FATAL_ERROR "bare_app: DISPLAY_SDL needs SDL2 (apt install libsdl2-dev) "
				    "or switch it off: make menuconfig")
	endif()
endif()

if(CONFIG_BLUETOOTH_BLUEZ)
	find_package(PkgConfig REQUIRED)
	pkg_check_modules(DBUS IMPORTED_TARGET dbus-1)
	if(NOT DBUS_FOUND)
		message(FATAL_ERROR "bare_app: BLUETOOTH_BLUEZ needs libdbus-1 (apt install libdbus-1-dev) "
				    "or switch it off: make menuconfig")
	endif()
endif()

if(CONFIG_STREAM)
	find_package(PkgConfig REQUIRED)
	pkg_check_modules(OPENH264 IMPORTED_TARGET openh264)
	if(NOT OPENH264_FOUND)
		message(FATAL_ERROR "bare_app: STREAM needs OpenH264 (openh264.pc) or switch it off")
	endif()
endif()
# The stream's sound for a browser (src/stream/mp2.c): FFmpeg's headers
# only, libavcodec is loaded at run time. Without them the browser gets the
# picture alone. FFMPEG_INCLUDE_DIR: headers without a libavcodec.pc (the
# host tests).
if(CONFIG_STREAM OR CONFIG_BUILD_TESTS)
	set(FFMPEG_INCLUDE_DIR "" CACHE PATH "FFmpeg's headers for the stream's MP2 sound")
	if(FFMPEG_INCLUDE_DIR)
		set(MP2_HEADERS ON)
		set(MP2_INCLUDE_DIRS ${FFMPEG_INCLUDE_DIR})
	else()
		find_package(PkgConfig REQUIRED)
		pkg_check_modules(AVCODEC_HEADERS libavcodec libavutil)
		# none in the list: they are in the compiler's own path (the sysroot)
		set(MP2_HEADERS ${AVCODEC_HEADERS_FOUND})
		set(MP2_INCLUDE_DIRS ${AVCODEC_HEADERS_INCLUDE_DIRS})
	endif()
	if(MP2_HEADERS)
		message(STATUS "bare_app: the stream's MP2 sound with FFmpeg's headers ${MP2_INCLUDE_DIRS}")
	else()
		message(STATUS "bare_app: no FFmpeg headers: a browser gets the stream without sound")
	endif()
endif()

# ---- toolkit independent part: no LVGL include path here --------------------
set(CORE_SOURCES
	src/core/bus.c
	src/core/frametimes.c
	src/core/gp_names.c
	src/core/input.c
	src/core/joystick.c
	src/core/log.c
	src/core/mainloop.c
	src/core/motion.c
	src/core/msgq.c
	src/core/remap.c
	src/core/util.c
	src/core/volume.c
	src/hal/platform.c
	src/services/config.c
	src/services/services.c
	src/services/wifi.c
	src/services/sound.c
	src/gui/ctx.c
	src/gui/action.c
	src/gui/notify.c
	src/gui/control/control.c
	src/gui/control/ctl_basic.c
	src/gui/control/ctl_settings.c
	src/gui/control/ctl_display.c
	src/gui/control/ctl_power.c
	src/gui/control/ctl_audio.c
	src/gui/control/ctl_wifi.c
	src/gui/control/ctl_usb_disk.c
	src/gui/control/ctl_update.c
	src/gui/control/ctl_memcal.c
	src/gui/control/ctl_install.c
	src/gui/view/core/i18n.c
	src/gui/view/core/view.c
	src/gui/view/core/view_input.c
	src/gui/view/core/view_video.c
	src/gui/view/core/view_ctl.c
)
macro(add_if cond)
	if(${cond})
		list(APPEND CORE_SOURCES ${ARGN})
	endif()
endmacro()
add_if(CONFIG_PLATFORM_OGA      src/platforms/oga.c)
add_if(CONFIG_PLATFORM_OGU      src/platforms/ogu.c)
add_if(CONFIG_PLATFORM_PC       src/platforms/pc.c)
add_if(CONFIG_DISPLAY_DRM       src/drivers/display_drm.c)
add_if(CONFIG_DISPLAY_FBDEV     src/drivers/display_fbdev.c)
add_if(CONFIG_DISPLAY_MEM       src/drivers/display_mem.c)
add_if(CONFIG_DISPLAY_SDL       src/drivers/sdl.c)
add_if(CONFIG_INPUT_EVDEV       src/drivers/input_evdev.c)
add_if(CONFIG_INPUT_HID         src/drivers/input_hid.c)
add_if(CONFIG_INPUT_PAD         src/drivers/input_pad.c)
add_if(CONFIG_INPUT_SCRIPT      src/drivers/input_script.c)
add_if(CONFIG_INPUT_IMU         src/drivers/input_imu.c)
add_if(CONFIG_POWER             src/drivers/sysfs.c)
add_if(CONFIG_BACKLIGHT         src/drivers/sysfs.c)
if(CONFIG_PLATFORM_OGA OR CONFIG_PLATFORM_OGU)
	add_if(CONFIG_AUDIO     src/drivers/mixer_alsa.c)
	add_if(CONFIG_SOUND_FEEDBACK src/drivers/pcm_alsa.c)
	add_if(CONFIG_WIFI      src/drivers/wifi_wpa.c)
endif()
# the plug as an evdev switch (the OGU's): on the PC for the tests
add_if(CONFIG_AUDIO             src/drivers/jack_evdev.c)
if(CONFIG_PLATFORM_PC AND (CONFIG_AUDIO OR CONFIG_WIFI OR CONFIG_POWER OR CONFIG_BLUETOOTH))
	list(APPEND CORE_SOURCES src/drivers/sim.c)
endif()
add_if(CONFIG_VIDEO_TESTPATTERN src/media/mailbox.c src/media/testpattern.c)
add_if(CONFIG_VIEW_HEADLESS     src/gui/view/headless/headless.c)
add_if(CONFIG_GAME_DOOM         src/games/doom.c)
add_if(CONFIG_GAME_HOMM3        src/games/homm3.c)
add_if(CONFIG_GAME_HALFLIFE     src/games/halflife.c)
add_if(CONFIG_GAME_WINE         src/games/wine.c src/games/ini.c src/games/ini_layer.c)
add_if(CONFIG_GAME_NATIVE       src/games/native.c src/games/ini.c src/games/ini_layer.c)
add_if(CONFIG_GAME_BENCH        src/games/bench.c)
add_if(CONFIG_SCREEN_MEDIA      src/games/media.c)
add_if(CONFIG_SYSMON            src/services/sysmon.c src/gui/control/ctl_sysmon.c)
add_if(CONFIG_BLUETOOTH         src/services/bt.c src/services/bt_idle.c src/gui/control/ctl_bt.c)
add_if(CONFIG_BLUETOOTH_BLUEZ   src/drivers/bt_bluez.c src/drivers/bluealsa.c)
add_if(CONFIG_AUDIO_ROUTE       src/audio/route.c src/drivers/pcm_alsa.c)
add_if(CONFIG_SCREEN_FILES      src/services/files.c src/gui/control/ctl_files.c)
add_if(CONFIG_SCREEN_TASKS      src/services/tasks.c src/gui/control/ctl_tasks.c)
add_if(CONFIG_SCREEN_BATTERY    src/services/battlog.c src/gui/control/ctl_battery.c
				src/gui/view/core/battgraph.c)
if((CONFIG_SCREEN_TASKS OR CONFIG_GAMES) AND NOT CONFIG_SYSMON)
	# its readings of the cores, memory... (the tasks screen, ctl_state)
	list(APPEND CORE_SOURCES src/services/sysmon.c)
endif()
add_if(CONFIG_STREAM            src/stream/stream.c src/stream/rtp.c src/stream/ts.c src/stream/mp2.c src/stream/session.c src/stream/h264.c src/stream/h264_v4l2.c
				src/media/mailbox.c src/drivers/pcm_alsa.c)
# games.c also without games: the home screen's code asks it of the games
# it has none of
list(APPEND CORE_SOURCES src/games/games.c)
# snapshots and the stream compose the layers
list(APPEND CORE_SOURCES src/media/shot.c)
add_if(CONFIG_GAMES             src/games/game_proc.c src/games/game_msgq.c src/games/game_log.c src/games/game_errors.c
				 src/gui/control/ctl_report.c src/gui/control/ctl_heal.c src/gui/control/ctl_backup.c
				 src/gui/control/ctl_state.c src/gui/control/ctl_web.c)
if(CONFIG_DISPLAY_DRM OR CONFIG_DISPLAY_FBDEV)
	list(APPEND CORE_SOURCES src/drivers/blit.c src/drivers/console.c)
elseif(CONFIG_BUILD_TESTS)
	list(APPEND CORE_SOURCES src/drivers/blit.c)
endif()
if(CONFIG_INPUT_HOTPLUG OR CONFIG_POWER_UEVENT OR CONFIG_INPUT_IMU OR CONFIG_BUILD_TESTS)
	list(APPEND CORE_SOURCES src/core/uevent.c)
endif()
if(CONFIG_BUILD_TESTS)
	# unit tested even when unused
	list(APPEND CORE_SOURCES src/media/mailbox.c src/stream/rtp.c src/stream/ts.c src/stream/mp2.c src/stream/session.c)
endif()
list(REMOVE_DUPLICATES CORE_SOURCES)
if(MP2_HEADERS)
	# FFmpeg's headers for this file alone
	set_source_files_properties(src/stream/mp2.c PROPERTIES COMPILE_DEFINITIONS HAVE_MP2=1)
	if(MP2_INCLUDE_DIRS)
		set_source_files_properties(src/stream/mp2.c PROPERTIES INCLUDE_DIRECTORIES "${MP2_INCLUDE_DIRS}")
	endif()
endif()

add_library(bare_app_core STATIC ${CORE_SOURCES})
target_include_directories(bare_app_core PUBLIC src)
# CONFIG_* of the Kconfig in every bare_app source (not in LVGL)
target_compile_options(bare_app_core PUBLIC "SHELL:-include ${KCONFIG_HEADER}")
target_compile_definitions(bare_app_core PRIVATE
	BARE_APP_SHARE_DIR="${CMAKE_INSTALL_PREFIX}/share/bare_app")
target_compile_options(bare_app_core PRIVATE ${WARN})
target_link_libraries(bare_app_core PUBLIC Threads::Threads m ${CMAKE_DL_LIBS})
if(CONFIG_DISPLAY_SDL)
	target_link_libraries(bare_app_core PUBLIC PkgConfig::SDL2)
endif()
if(CONFIG_STREAM)
	target_link_libraries(bare_app_core PUBLIC PkgConfig::OPENH264)
endif()
if(CONFIG_BLUETOOTH_BLUEZ)
	target_link_libraries(bare_app_core PUBLIC PkgConfig::DBUS)
endif()

# ---- LVGL view backend: the only target that sees LVGL ----------------------
if(CONFIG_VIEW_LVGL)
	set(LVGL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lvgl CACHE PATH "LVGL source tree")
	set(LVGL_BACKEND_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/gui/view/lvgl)
	set(LV_BUILD_CONF_PATH ${LVGL_BACKEND_DIR}/lv_conf.h CACHE PATH "" FORCE)
	set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
	set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
	set(CONFIG_LV_USE_THORVG OFF CACHE BOOL "" FORCE)
	set(CONFIG_LV_USE_THORVG_INTERNAL OFF CACHE BOOL "" FORCE)
	set(LV_FETCH_DEPENDENCIES OFF CACHE BOOL "" FORCE)
	set(LV_BUILD_INSTALL OFF CACHE BOOL "" FORCE)
	# One self-contained binary: Buildroot passes BUILD_SHARED_LIBS=ON, and
	# a liblvgl.so would not be installed (LVGL install rules are off)
	set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
	add_subdirectory(${LVGL_DIR} lvgl EXCLUDE_FROM_ALL)

	set(LVGL_SOURCES
		src/gui/view/lvgl/backend.c
		src/gui/view/lvgl/port_display.c
		src/gui/view/lvgl/port_input.c
		src/gui/view/lvgl/widget.c
		src/gui/view/lvgl/screens.c
		src/gui/view/lvgl/widgets/statusbar.c
		src/gui/view/lvgl/widgets/battery.c
		src/gui/view/lvgl/widgets/console.c
		src/gui/view/lvgl/widgets/dialog.c
		src/gui/view/lvgl/widgets/quick.c
		src/gui/view/lvgl/widgets/power.c
		src/gui/view/lvgl/widgets/lock.c
		src/gui/view/lvgl/widgets/list.c
		src/gui/view/lvgl/widgets/notify.c
		src/gui/view/lvgl/widgets/keyboard.c
		src/gui/view/lvgl/widgets/padmap.c
		src/gui/view/lvgl/widgets/covers.c
		src/gui/view/lvgl/widgets/close_ask.c
		src/gui/view/lvgl/screens/home.c
	)
	if(CONFIG_UI_FONT_CYRILLIC)
		list(APPEND LVGL_SOURCES src/gui/view/lvgl/fonts/ui_font_14.c
					 src/gui/view/lvgl/fonts/ui_font_20.c
					 src/gui/view/lvgl/fonts/ui_font_28.c
					 src/gui/view/lvgl/fonts/ui_font_clock.c)
	endif()
	if(CONFIG_SCREEN_SETTINGS)
		list(APPEND LVGL_SOURCES src/gui/view/lvgl/screens/settings.c
					 src/gui/view/lvgl/screens/update.c
					 src/gui/view/lvgl/screens/memcal.c
					 src/gui/view/lvgl/screens/install.c
					 src/gui/view/lvgl/screens/web.c)
		if(CONFIG_INPUT_IMU)
			list(APPEND LVGL_SOURCES src/gui/view/lvgl/screens/motion.c)
		endif()
	endif()
	if(CONFIG_SCREEN_INPUT_TEST)
		list(APPEND LVGL_SOURCES src/gui/view/lvgl/screens/input_test.c)
	endif()
	if(CONFIG_SCREEN_LAYERS)
		list(APPEND LVGL_SOURCES src/gui/view/lvgl/screens/layers.c)
	endif()
	if(CONFIG_GAMES)
		list(APPEND LVGL_SOURCES src/gui/view/lvgl/screens/game.c
					 src/gui/view/lvgl/screens/controls.c
					 src/gui/view/lvgl/screens/options.c)
	endif()
	# the devices the controls screen draws (widgets/padmap.c): their
	# descriptions, data in files of their own, in the program
	file(GLOB DEVICE_FILES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/gui/devices/*.ini)
	list(SORT DEVICE_FILES)
	set(DEVICE_TEXTS ${CMAKE_CURRENT_BINARY_DIR}/device_texts.c)
	string(REPLACE ";" "|" device_list "${DEVICE_FILES}")	# one argument
	add_custom_command(OUTPUT ${DEVICE_TEXTS}
		COMMAND ${CMAKE_COMMAND} -DOUT=${DEVICE_TEXTS} "-DFILES=${device_list}"
			-P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_devices.cmake
		VERBATIM
		DEPENDS ${DEVICE_FILES} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_devices.cmake
		COMMENT "the devices' descriptions")
	list(APPEND LVGL_SOURCES ${DEVICE_TEXTS})
	if(CONFIG_SCREEN_USB_DISK)
		list(APPEND LVGL_SOURCES src/gui/view/lvgl/screens/usb_disk.c)
	endif()
	if(CONFIG_SCREEN_FILES)
		list(APPEND LVGL_SOURCES src/gui/view/lvgl/screens/files.c)
		if(CONFIG_GAMES AND CONFIG_SCREEN_SETTINGS)
			# the settings' list of games: their sizes by the files' jobs
			list(APPEND LVGL_SOURCES src/gui/view/lvgl/screens/settings_games.c)
		endif()
	endif()
	if(CONFIG_SCREEN_TASKS)
		list(APPEND LVGL_SOURCES src/gui/view/lvgl/screens/tasks.c)
	endif()
	if(CONFIG_SCREEN_BATTERY)
		list(APPEND LVGL_SOURCES src/gui/view/lvgl/screens/battery.c)
	endif()
	if(CONFIG_SCREEN_MEDIA)
		list(APPEND LVGL_SOURCES src/gui/view/lvgl/screens/media.c)
	endif()
	if(CONFIG_SYSMON)
		list(APPEND LVGL_SOURCES src/gui/view/lvgl/widgets/sysmon.c)
	endif()
	if(CONFIG_SCREEN_WIFI)
		list(APPEND LVGL_SOURCES src/gui/view/lvgl/screens/wifi.c
					 src/gui/view/lvgl/screens/wifi_key.c)
	endif()
	if(CONFIG_SCREEN_BLUETOOTH)
		list(APPEND LVGL_SOURCES src/gui/view/lvgl/screens/bluetooth.c)
	endif()
	add_library(bare_app_view_lvgl STATIC ${LVGL_SOURCES})
	target_include_directories(bare_app_view_lvgl PRIVATE ${LVGL_BACKEND_DIR})
	target_compile_options(bare_app_view_lvgl PRIVATE ${WARN})
	target_link_libraries(bare_app_view_lvgl PRIVATE bare_app_core lvgl::lvgl)
endif()

# ---- application -------------------------------------------------------------
add_executable(bare_app src/main.c)
target_compile_options(bare_app PRIVATE ${WARN})
# LVGL's (empty here) C++ sources make CMake add libstdc++; --as-needed drops it
target_link_options(bare_app PRIVATE -Wl,--gc-sections -Wl,--as-needed)
if(CONFIG_VIEW_LVGL)
	target_link_libraries(bare_app PRIVATE bare_app_view_lvgl)
endif()
target_link_libraries(bare_app PRIVATE bare_app_core m)
install(TARGETS bare_app RUNTIME DESTINATION bin)
# what the game screen says of a launch that failed (games/game_errors.h)
if(CONFIG_GAMES)
	install(FILES data/errors.ini DESTINATION share/bare_app)
endif()
# alsa-lib's "default" of Windows games on the loopback (games/wine.c)
if(CONFIG_GAME_WINE)
	install(FILES data/wine-alsa.conf DESTINATION share/bare_app)
endif()

# ---- Doom: a separate program under GPLv2 in ports/doom ----------------------
# Nothing of it is linked into bare_app (see src/games/doom.c)
if(CONFIG_GAME_DOOM)
	add_subdirectory(ports/doom)
endif()

# ---- Windows games: bare_app_wine in ports/wine --------------------------------
if(CONFIG_GAME_WINE)
	add_subdirectory(ports/wine)
endif()

# ---- the stress test: bare_app_bench in ports/bench ------------------------------
if(CONFIG_GAME_BENCH)
	add_subdirectory(ports/bench)
endif()

# ---- the media viewer's player: bare_app_media in ports/media -------------------
if(CONFIG_SCREEN_MEDIA)
	add_subdirectory(ports/media)
endif()

# ---- host tests ----------------------------------------------------------------
if(CONFIG_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
	enable_testing()
	add_executable(test_core tests/test_core.c)
	target_compile_options(test_core PRIVATE ${WARN})
	target_link_libraries(test_core PRIVATE bare_app_core m)
	target_compile_definitions(test_core PRIVATE BARE_APP_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
	add_test(NAME core COMMAND test_core)
	find_package(Python3 COMPONENTS Interpreter QUIET)
	# the UI fonts as tools/gen_fonts.sh makes them (every icon kept)
	if(CONFIG_UI_FONT_CYRILLIC AND Python3_FOUND AND EXISTS /usr/share/fonts/truetype/noto/NotoSans-Regular.ttf
	   AND EXISTS /usr/share/fonts/truetype/font-awesome/fontawesome-webfont.ttf)
		add_test(NAME fonts COMMAND sh -c "rm -rf fonts && mkdir fonts && \"$0\" fonts && \
for f in fonts/*.c; do cmp \"$f\" \"$1/$(basename $f)\" || exit 1; done && echo ok"
			${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_fonts.sh ${CMAKE_CURRENT_SOURCE_DIR}/src/gui/view/lvgl/fonts
			WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
	endif()
	if(CONFIG_SCREEN_FILES AND Python3_FOUND)	# the editor's encodings on a corpus (tests/text_enc.py)
		add_executable(text_enc tests/text_enc.c)
		target_compile_options(text_enc PRIVATE ${WARN})
		target_link_libraries(text_enc PRIVATE bare_app_core m)
		add_test(NAME text_enc
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/text_enc.py
				$<TARGET_FILE:text_enc> ${CMAKE_CURRENT_BINARY_DIR}/text_enc.work)
	endif()
	if(MP2_HEADERS)	# the Layer II encoder is there to test (the machine's libavcodec)
		target_compile_definitions(test_core PRIVATE HAVE_MP2_TEST=1)
	endif()
	# the stream's server through its socket (RTSP and the browsers' GET),
	# with a fake encoder and route: the build without the stream only
	if(NOT CONFIG_STREAM)
		add_executable(test_stream tests/test_stream.c src/stream/stream.c)
		target_compile_options(test_stream PRIVATE ${WARN})
		target_link_libraries(test_stream PRIVATE bare_app_core m)
		if(MP2_HEADERS)
			target_compile_definitions(test_stream PRIVATE HAVE_MP2_TEST=1)
		endif()
		add_test(NAME stream COMMAND test_stream)
		set_tests_properties(stream PROPERTIES TIMEOUT 60)
	endif()
	# the volume of each sink (ctl_audio) with a mixer of its own
	if(CONFIG_AUDIO)
		add_executable(test_audio tests/test_audio.c)
		target_compile_options(test_audio PRIVATE ${WARN})
		target_link_libraries(test_audio PRIVATE bare_app_core m)
		add_test(NAME audio COMMAND test_audio)
	endif()
	# Bluetooth: the BlueZ driver's mirror on D-Bus messages, the service
	# and ctl_bt with a fake driver
	if(CONFIG_BLUETOOTH_BLUEZ)
		add_executable(test_bt tests/test_bt.c)
		target_compile_options(test_bt PRIVATE ${WARN})
		target_link_libraries(test_bt PRIVATE bare_app_core m)
		add_test(NAME bt COMMAND test_bt)
	endif()
	if(CONFIG_GAME_WINE)
		add_test(NAME wine_actions
			COMMAND ${CMAKE_COMMAND} -DWINE=$<TARGET_FILE:bare_app_wine>
				-P ${CMAKE_CURRENT_SOURCE_DIR}/tests/wine_actions.cmake)
		# its pure parts (ini_set), and the game's tree a start makes
		add_executable(test_wine tests/test_wine.c)
		target_include_directories(test_wine PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/ports/wine)
		target_compile_options(test_wine PRIVATE ${WARN})
		target_link_libraries(test_wine PRIVATE m)
		add_test(NAME wine_units COMMAND test_wine)
		if(Python3_FOUND)
			add_test(NAME wine_tree
				COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/wine_tree.py
					$<TARGET_FILE:bare_app_wine> ${CMAKE_CURRENT_BINARY_DIR}/wine_tree.work)
		endif()
	endif()
	# the devices the controls screen draws: each description against its
	# platform's driver and itself
	if(CONFIG_VIEW_LVGL AND Python3_FOUND)
		add_test(NAME devices COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/devices.py)
	endif()
	add_test(NAME headless_smoke
		COMMAND ${CMAKE_COMMAND} -DBARE_APP=$<TARGET_FILE:bare_app>
			-P ${CMAKE_CURRENT_SOURCE_DIR}/tests/headless_smoke.cmake)
	# the external pads' triggers: the file, the settings row, core/input
	if(CONFIG_VIEW_LVGL AND CONFIG_INPUT_PAD AND CONFIG_GAMES AND CONFIG_INPUT_SCRIPT)
		set(cats 1)	# above Devices on the settings screen: Wi-Fi, Bluetooth, Screen, Sound
		foreach(c CONFIG_AUDIO CONFIG_SCREEN_BLUETOOTH)
			if(${c})
				math(EXPR cats "${cats} + 1")
			endif()
		endforeach()
		if(CONFIG_WIFI AND CONFIG_SCREEN_WIFI)
			math(EXPR cats "${cats} + 1")
		endif()
		add_test(NAME pad_triggers
			COMMAND ${CMAKE_COMMAND} -DBARE_APP=$<TARGET_FILE:bare_app> -DDOWNS=${cats}
				-P ${CMAKE_CURRENT_SOURCE_DIR}/tests/pad_triggers.cmake)
	endif()
	# a game of game_ipc_client.h, started from the menu by its game.ini
	if(CONFIG_GAME_NATIVE AND CONFIG_VIEW_LVGL)
		add_executable(fake_game tests/fake_game.c)
		target_include_directories(fake_game PRIVATE src)
		target_compile_options(fake_game PRIVATE ${WARN})
		file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/test-games/fake/game.ini
		     CONTENT "name = Fake game\nexe = $<TARGET_FILE:fake_game>\n")
		add_test(NAME game_smoke
			COMMAND ${CMAKE_COMMAND} -DBARE_APP=$<TARGET_FILE:bare_app>
				-DGAMES_DIR=${CMAKE_CURRENT_BINARY_DIR}/test-games
				-P ${CMAKE_CURRENT_SOURCE_DIR}/tests/game_smoke.cmake)
		add_test(NAME game_data
			COMMAND ${CMAKE_COMMAND} -DBARE_APP=$<TARGET_FILE:bare_app>
				-DGAMES_DIR=${CMAKE_CURRENT_BINARY_DIR}/test-games
				-P ${CMAKE_CURRENT_SOURCE_DIR}/tests/game_data.cmake)
		add_test(NAME game_layer
			COMMAND ${CMAKE_COMMAND} -DBARE_APP=$<TARGET_FILE:bare_app>
				-DGAMES_DIR=${CMAKE_CURRENT_BINARY_DIR}/test-games
				-P ${CMAKE_CURRENT_SOURCE_DIR}/tests/game_layer.cmake)
		add_test(NAME game_state
			COMMAND ${CMAKE_COMMAND} -DBARE_APP=$<TARGET_FILE:bare_app>
				-DGAMES_DIR=${CMAKE_CURRENT_BINARY_DIR}/test-games
				-P ${CMAKE_CURRENT_SOURCE_DIR}/tests/game_state.cmake)
		add_test(NAME game_log
			COMMAND ${CMAKE_COMMAND} -DBARE_APP=$<TARGET_FILE:bare_app>
				-DGAMES_DIR=${CMAKE_CURRENT_BINARY_DIR}/test-games
				-DERRORS=${CMAKE_CURRENT_SOURCE_DIR}/data/errors.ini
				-P ${CMAKE_CURRENT_SOURCE_DIR}/tests/game_log.cmake)
		# the screens' invariants (ARCHITECTURE.md, "Сетка экранов"):
		# the sticks as the D-pad in the menus
		find_package(Python3 COMPONENTS Interpreter QUIET)
		if(Python3_Interpreter_FOUND AND CONFIG_INPUT_SCRIPT)
			add_test(NAME ui_nav
				COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui_nav.py
					$<TARGET_FILE:bare_app> $<TARGET_FILE:fake_game>
					${CMAKE_CURRENT_BINARY_DIR}/ui_nav)
			set_tests_properties(ui_nav PROPERTIES TIMEOUT 600)
			# the close of a game (invariant 13): one way for all, the tile at once
			add_test(NAME game_close
				COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/game_close.py
					$<TARGET_FILE:bare_app> $<TARGET_FILE:fake_game>
					${CMAKE_CURRENT_BINARY_DIR}/game_close)
			set_tests_properties(game_close PROPERTIES TIMEOUT 600)
			# every setting reachable (invariant 14), one volume (B1), the
			# marks of changed values (invariant 10), the editor's encodings
			add_test(NAME ui_settings
				COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui_settings.py
					$<TARGET_FILE:bare_app> $<TARGET_FILE:fake_game>
					${CMAKE_CURRENT_BINARY_DIR}/ui_settings)
			set_tests_properties(ui_settings PROPERTIES TIMEOUT 600)
			# B-2's components: one notification, one keyboard, the controls'
			# drawing, the library's covers made once
			add_test(NAME ui_widgets
				COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui_widgets.py
					$<TARGET_FILE:bare_app> $<TARGET_FILE:fake_game>
					${CMAKE_CURRENT_BINARY_DIR}/ui_widgets)
			set_tests_properties(ui_widgets PROPERTIES TIMEOUT 1500)
			# the controls of every game of the SDK's repository (B-2's review 4)
			add_test(NAME ui_recipes
				COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui_widgets.py
					$<TARGET_FILE:bare_app> $<TARGET_FILE:fake_game>
					${CMAKE_CURRENT_BINARY_DIR}/ui_recipes recipes)
			set_tests_properties(ui_recipes PROPERTIES TIMEOUT 2700)
			# a row's entity (B-2's review 1): what is done is done to what it showed
			add_test(NAME ui_rows
				COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui_rows.py
					$<TARGET_FILE:bare_app> $<TARGET_FILE:fake_game>
					${CMAKE_CURRENT_BINARY_DIR}/ui_rows)
			set_tests_properties(ui_rows PROPERTIES TIMEOUT 1500)
			# the USB disk (round 2's R1): one command at a time, no press kept
			add_test(NAME usb_disk
				COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/usb_disk.py
					$<TARGET_FILE:bare_app> ${CMAKE_CURRENT_BINARY_DIR}/usb_disk)
			set_tests_properties(usb_disk PROPERTIES TIMEOUT 600)
			# the power menu and the lock screen's order (round 2's R2, R3)
			add_test(NAME power_lock
				COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/power_lock.py
					$<TARGET_FILE:bare_app> ${CMAKE_CURRENT_BINARY_DIR}/power_lock)
			set_tests_properties(power_lock PROPERTIES TIMEOUT 600)
			# the settings' list of games, a game's data and deleting it (round 2's run 2)
			add_test(NAME ui_games
				COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui_games.py
					$<TARGET_FILE:bare_app> $<TARGET_FILE:fake_game>
					${CMAKE_CURRENT_BINARY_DIR}/ui_games)
			set_tests_properties(ui_games PROPERTIES TIMEOUT 1200)
			# whole rows and the bar of every list, at both sizes
			add_test(NAME ui_lists
				COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui_lists.py
					$<TARGET_FILE:bare_app> $<TARGET_FILE:fake_game>
					${CMAKE_CURRENT_BINARY_DIR}/ui_lists)
			set_tests_properties(ui_lists PROPERTIES TIMEOUT 2400)
		endif()
	endif()
endif()
