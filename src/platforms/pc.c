/*
 * Host PC.
 *
 *   pc      SDL window and keyboard when built with SDL2, otherwise the
 *           display in memory; input script from stdin in both cases
 *   pc-mem  always the display in memory, with a video layer under the UI
 *           like the OGA: tests and scripted screenshots without a window
 *           (BARE_APP_SHOT=file.ppm)
 *   pc-wide pc-mem at the GO Ultra's 854x480
 *   pc-bt   pc-wide with the computer's own bluetoothd (BLUETOOTH_BLUEZ),
 *           without an agent of ours: pairing stays with the desktop
 */
#include <stddef.h>

#include "drivers/display_mem.h"
#include "drivers/input_script.h"
#include "drivers/sim.h"
#include "drivers/input_imu.h"
#include "drivers/input_pad.h"
#ifdef CONFIG_BLUETOOTH_BLUEZ
#include "drivers/bt_bluez.h"
#endif
#include "hal/platform.h"

#ifdef CONFIG_DISPLAY_SDL
#include "drivers/sdl.h"
#endif

static const struct mem_display_params mem_params = { .width = 480, .height = 320 };
/* like the OGA with DRM planes: video under a UI with alpha */
static const struct mem_display_params mem_layers_params = {
	.width = 480, .height = 320, .video_layer = true,
};
static const struct mem_display_params mem_wide_params = {
	.width = 854, .height = 480, .video_layer = true,
};
static const struct script_params script_params = { .interval_ms = 150 };

const struct platform platform_pc = {
	.name = "pc",
	.compatible = NULL,
	.displays = {
#ifdef CONFIG_DISPLAY_SDL
		{ &display_sdl, &(const struct sdl_params){ .width = 480, .height = 320, .zoom = 2 } },
#endif
		{ &display_mem, &mem_params },
	},
	.inputs = {
#ifdef CONFIG_INPUT_SDL
		{ &input_sdl, NULL },
#endif
		{ &input_script, &script_params },
#ifdef CONFIG_INPUT_IMU
		/* the motion sensor plugged into the computer */
		{ &input_imu, IMU_PARAMS_PICO },
#endif
#ifdef CONFIG_INPUT_PAD
		/* the computer's pads */
		{ &input_pad, NULL },
#endif
	},
#ifdef CONFIG_AUDIO
	.mixer = { &mixer_sim, NULL },
#endif
#ifdef CONFIG_WIFI
	.wifi = { &wifi_sim, NULL },
#endif
#ifdef CONFIG_BLUETOOTH
	.bt = { &bt_sim, NULL },
#endif
#ifdef CONFIG_POWER
	.power = { &power_sim, NULL },
#endif
	.backlight = { &backlight_sim, NULL },
	.quit_combo = GP_BIT(GP_F6),
	.config_path = "~/.config/bare_app.conf",
	.battery_log = "~/.config/bare_app-battery",
	.look = "oga",	/* 480x320: the Go Advance's screen */
};

const struct platform platform_pc_mem = {
	.name = "pc-mem",
	.compatible = NULL,
	.displays = { { &display_mem, &mem_layers_params } },
	.inputs = {
		{ &input_script, &script_params },
	},
#ifdef CONFIG_AUDIO
	.mixer = { &mixer_sim, NULL },
#endif
#ifdef CONFIG_WIFI
	.wifi = { &wifi_sim, NULL },
#endif
#ifdef CONFIG_BLUETOOTH
	.bt = { &bt_sim, NULL },
#endif
#ifdef CONFIG_POWER
	.power = { &power_sim, NULL },
#endif
	.backlight = { &backlight_sim, NULL },
	.quit_combo = GP_BIT(GP_F6),
	.look = "oga",	/* 480x320: the Go Advance's screen */
};

const struct platform platform_pc_wide = {
	.name = "pc-wide",
	.compatible = NULL,
	.displays = { { &display_mem, &mem_wide_params } },
	.inputs = {
		{ &input_script, &script_params },
	},
#ifdef CONFIG_AUDIO
	.mixer = { &mixer_sim, NULL },
#endif
#ifdef CONFIG_WIFI
	.wifi = { &wifi_sim, NULL },
#endif
#ifdef CONFIG_BLUETOOTH
	.bt = { &bt_sim, NULL },
#endif
#ifdef CONFIG_POWER
	.power = { &power_sim, NULL },
#endif
	.backlight = { &backlight_sim, NULL },
	.quit_combo = GP_BIT(GP_F6),
	.look = "ogu",	/* 854x480: the GO Ultra's */
};

#ifdef CONFIG_BLUETOOTH_BLUEZ
const struct platform platform_pc_bt = {
	.name = "pc-bt",
	.compatible = NULL,
	.displays = { { &display_mem, &mem_wide_params } },
	.inputs = {
		{ &input_script, &script_params },
	},
#ifdef CONFIG_AUDIO
	.mixer = { &mixer_sim, NULL },
#endif
	.bt = { &bt_bluez, &(const struct bt_bluez_params){ .agent = false } },
	.quit_combo = GP_BIT(GP_F6),
	.look = "ogu",	/* 854x480: the GO Ultra's */
};
#endif
