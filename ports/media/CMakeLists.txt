# bare_app_media: the media viewer's player (SCREEN_MEDIA). A program of its
# own, like the games: FFmpeg's libraries (LGPL, linked as shared
# libraries) and ALSA, frames over games/game_ipc.h, its state in
# games/media_status.h.
find_package(PkgConfig REQUIRED)
pkg_check_modules(MEDIA_LIBS REQUIRED IMPORTED_TARGET
	libavformat libavcodec libavutil libswscale libswresample alsa)
add_executable(bare_app_media bare_app_media.c)
# next to bare_app: that is where it looks for it
set_target_properties(bare_app_media PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})
# bare_app's src/ only for the exchange: games/game_ipc_client.h,
# games/media_status.h, core/input.h (headers)
target_include_directories(bare_app_media PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_compile_options(bare_app_media PRIVATE ${WARN})
target_link_options(bare_app_media PRIVATE -Wl,--gc-sections -Wl,--as-needed)
target_link_libraries(bare_app_media PRIVATE PkgConfig::MEDIA_LIBS Threads::Threads m)
install(TARGETS bare_app_media RUNTIME DESTINATION bin)
