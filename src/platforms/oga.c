/*
 * ODROID-GO Advance (rev 1.0, rev 1.1 Black Edition) and ODROID-GO Super.
 * Codes come from rk3326-odroid-go*.dts; a revision without some key or
 * axis simply never reports it.
 */
#include <linux/input-event-codes.h>
#include <stddef.h>

#include "drivers/display_drm.h"
#include "drivers/display_fbdev.h"
#include "drivers/input_evdev.h"
#include "drivers/input_hid.h"
#include "drivers/input_imu.h"
#include "drivers/mixer_alsa.h"
#include "drivers/pcm_alsa.h"
#include "drivers/sysfs.h"
#include "drivers/wifi_wpa.h"
#include "hal/platform.h"

static const struct evdev_key_map oga_keys[] = {
	{ BTN_DPAD_UP, GP_UP }, { BTN_DPAD_DOWN, GP_DOWN },
	{ BTN_DPAD_LEFT, GP_LEFT }, { BTN_DPAD_RIGHT, GP_RIGHT },
	{ BTN_EAST, GP_A }, { BTN_SOUTH, GP_B }, { BTN_NORTH, GP_X }, { BTN_WEST, GP_Y },
	{ BTN_TL, GP_L1 }, { BTN_TR, GP_R1 }, { BTN_TL2, GP_L2 }, { BTN_TR2, GP_R2 },
	{ BTN_SELECT, GP_SELECT }, { BTN_START, GP_START },
	{ BTN_TRIGGER_HAPPY1, GP_F1 }, { BTN_TRIGGER_HAPPY2, GP_F2 },
	{ BTN_TRIGGER_HAPPY3, GP_F3 }, { BTN_TRIGGER_HAPPY4, GP_F4 },
	{ BTN_TRIGGER_HAPPY5, GP_F5 }, { BTN_TRIGGER_HAPPY6, GP_F6 },
	{ KEY_VOLUMEUP, GP_VOL_UP }, { KEY_VOLUMEDOWN, GP_VOL_DOWN },
	{ 0 }
};

/* The power key is the PMIC's (rk817), a device of its own */
static const struct evdev_key_map oga_power_keys[] = {
	{ KEY_POWER, GP_POWER },
	{ 0 }
};

static const struct evdev_axis_map oga_axes[] = {
	/* the ADC reads the X direction of the stick mirrored */
	{ ABS_X, GP_AXIS_LX, true }, { ABS_Y, GP_AXIS_LY, false },
	{ ABS_RX, GP_AXIS_RX, false }, { ABS_RY, GP_AXIS_RY, false },	/* Super only */
	{ 0, GP_AXIS_COUNT, false }
};

static const char *const oga_compatible[] = {
	"hardkernel,rk3326-odroid-go2",
	"hardkernel,rk3326-odroid-go2-v11",
	"hardkernel,rk3326-odroid-go3",
	NULL
};

const struct platform platform_oga = {
	.name = "oga",
	.compatible = oga_compatible,
	.displays = {
		/* planes: video under the UI; fbdev if DRM is busy or missing */
#ifdef CONFIG_DISPLAY_DRM
		{ &display_drm, &(const struct drm_params){
			.device = "/dev/dri/card0", .tty = "/dev/tty1", .rotation = HAL_ROT_AUTO } },
#endif
#ifdef CONFIG_DISPLAY_FBDEV
		{ &display_fbdev, &(const struct fbdev_params){
			.device = "/dev/fb0", .tty = "/dev/tty1", .rotation = HAL_ROT_AUTO } },
#endif
	},
	.inputs = {
		{ &input_evdev, &(const struct evdev_params){ .name = "gpio-keys", .keys = oga_keys } },
		{ &input_evdev, &(const struct evdev_params){
			.name = "adc-joystick", .axes = oga_axes } },
		{ &input_evdev, &(const struct evdev_params){ .name = "rk805 pwrkey", .keys = oga_power_keys } },
#ifdef CONFIG_INPUT_HID
		{ &input_hid, NULL },
#endif
#ifdef CONFIG_INPUT_IMU
		/* a motion sensor on the USB port: gyro aiming */
		{ &input_imu, IMU_PARAMS_PICO },
#endif
	},
#ifdef CONFIG_POWER
	.power = { &power_sysfs, &(const struct power_sysfs_params){
		.battery = "/sys/class/power_supply/rk817-battery",
		.charger = "/sys/class/power_supply/rk817-charger" } },
#endif
#ifdef CONFIG_BACKLIGHT
	.backlight = { &backlight_sysfs, &(const struct backlight_sysfs_params){
		.path = "/sys/class/backlight/backlight", .min_percent = 5 } },
#endif
#ifdef CONFIG_AUDIO
	/* rk817 codec: the output is not switched by the jack, userspace does it */
	.mixer = { &mixer_alsa, &(const struct mixer_alsa_params){
		.device = "/dev/snd/controlC0", .volume = "Master Playback Volume",
		.route = "Playback Mux", .route_speaker = "SPK", .route_headphones = "HP",
		.jack = "Headphones Jack" } },
#endif
#ifdef CONFIG_SOUND_FEEDBACK
	.pcm = { &pcm_alsa, &(const struct pcm_alsa_params){ .device = "/dev/snd/pcmC0D0p" } },
#endif
	.game_pcm = "/dev/snd/pcmC0D0p",
	.game_opts = (const char *const[]){
		/* Half-Life draws in software until the game's menu picks another
		 * renderer: the Cortex-A35 reads the GPU's frames slower than it
		 * draws them */
		"halflife.renderer=soft",
		/* one stick: it turns the view, the d-pad walks (the SDK's
		 * xash3d-fwgs package has the preset; version 3: the buttons
		 * as the SDK's other shooters, L1 the secondary fire, F4 the
		 * reload) */
		"halflife.gamepad=odroid_go_advance_3",
		/* Doom's one stick turns and walks, the d-pad walks and strafes */
		"doom.sticks=one",
		NULL },
#ifdef CONFIG_WIFI
	/* ESP8089 on the Black Edition; rev 1.0 has no wlan0 and never answers */
	.wifi = { &wifi_wpa, &(const struct wifi_wpa_params){
		.ctrl = "/var/run/wpa_supplicant/wlan0" } },
#endif
	.quit_combo = GP_BIT(GP_F6),
	.poweroff = "/sbin/poweroff",	/* busybox: init runs rcK, then powers off */
	.reboot = "/sbin/reboot",	/* the same, then restarts (kernel 0002: the RK817 resets) */
	.suspend = "/usr/sbin/pm-suspend",	/* the SDK's: suspend to RAM, the power key wakes */
	.clock = "/usr/sbin/rtc-clock",	/* the SDK's: the RK817's RTC (Settings > System) */
	/* 100 or 90%: kept full on the charger a battery swells */
	.charge_limit = "/usr/sbin/charge-limit",
	.config_path = "/etc/bare_app.conf",
	.battery_log = "/data/battery",
	.game_logs = "/data/logs",
	.report = "/usr/sbin/bare-report",
	/* A light stick: a finger resting on it from above tips it down by
	 * 0.1..0.4 of the reach at once and lets it creep back over 100..300 ms
	 * (touches from below do not jump). Measured 2026-11-17 on a Black
	 * Edition: the wider lower half and the touch filter hold back all of
	 * 55 such touches, pushes and flicks pass 20..70 ms later. */
	.stick_tune = &(const struct input_stick_tune){
		.deadzone = 0.15f, .deadzone_down = 0.25f, .sensitivity = 1, .touch_filter = true },
	.look = "oga",
	.card_dir = "/games",
	.data_dir = "/data",
};
