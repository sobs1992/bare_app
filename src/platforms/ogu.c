/*
 * ODROID-GO Ultra (Amlogic S922X). Codes come from
 * meson-g12b-odroid-go-ultra.dts; each stick is an evdev device of its
 * own. Screen: 480x854 panel mounted turned, DRM reports the rotation.
 */
#include <linux/input-event-codes.h>
#include <stddef.h>

#include "drivers/display_drm.h"
#include "drivers/display_fbdev.h"
#include "drivers/input_evdev.h"
#include "drivers/input_hid.h"
#include "drivers/input_imu.h"
#include "drivers/input_pad.h"
#include "drivers/jack_evdev.h"
#include "drivers/mixer_alsa.h"
#include "drivers/pcm_alsa.h"
#include "drivers/sysfs.h"
#include "drivers/wifi_wpa.h"
#ifdef CONFIG_BLUETOOTH_BLUEZ
#include "drivers/bt_bluez.h"
#endif
#include "hal/platform.h"

/*
 * The codec's headroom: the RK817 distorts input near full scale whatever
 * its volume (2026-11-29: Syberia's dialogues, its bell; clean 3 dB
 * lower). What bare_app writes to the device itself (its interface
 * sounds, the games' sound its route passes on from the loopback, Doom's)
 * is scaled by it here; alsa-lib's programs by the same factor in
 * /etc/asound.conf (the board's rootfs-overlay): "speaker", which
 * game_alsa gives native games and the media player, straight onto the
 * device at the program's own rate; "default", Windows games'
 * (WINEALSA_DEVICE), the same onto a dmix of it at 48 kHz. Two places,
 * alsa-lib's and ours: keep them equal.
 */
#define AUDIO_HEADROOM 0.708f	/* -3 dB */

static const struct evdev_key_map ogu_keys[] = {
	{ BTN_DPAD_UP, GP_UP }, { BTN_DPAD_DOWN, GP_DOWN },
	{ BTN_DPAD_LEFT, GP_LEFT }, { BTN_DPAD_RIGHT, GP_RIGHT },
	{ BTN_EAST, GP_A }, { BTN_SOUTH, GP_B }, { BTN_NORTH, GP_X }, { BTN_WEST, GP_Y },
	{ BTN_TL, GP_L1 }, { BTN_TR, GP_R1 }, { BTN_TL2, GP_L2 }, { BTN_TR2, GP_R2 },
	{ BTN_TRIGGER_HAPPY1, GP_F1 }, { BTN_TRIGGER_HAPPY2, GP_F2 },
	{ BTN_TRIGGER_HAPPY3, GP_F3 }, { BTN_TRIGGER_HAPPY4, GP_F4 },
	{ BTN_TRIGGER_HAPPY5, GP_F5 }, { BTN_TRIGGER_HAPPY6, GP_F6 },
	{ KEY_VOLUMEUP, GP_VOL_UP }, { KEY_VOLUMEDOWN, GP_VOL_DOWN },
	{ 0 }
};

/* The power key is the PMICs' (rk817/rk818), a device of its own */
static const struct evdev_key_map ogu_power_keys[] = {
	{ KEY_POWER, GP_POWER },
	{ 0 }
};

/* A pad on USB or Bluetooth as the device's own buttons, by place (A on
 * the right, B at the bottom); the F row for what it has and the device
 * has not: Start the game's menu (F1), Select F2, the sticks pressed F3
 * and F4, Capture F3 as well (Switch pads: hid-nintendo's BTN_Z; F3 is
 * the games' quick save), Home the quick menu (F6, held: quits the game) */
static const struct evdev_key_map ogu_pad_keys[] = {
	{ BTN_DPAD_UP, GP_UP }, { BTN_DPAD_DOWN, GP_DOWN },
	{ BTN_DPAD_LEFT, GP_LEFT }, { BTN_DPAD_RIGHT, GP_RIGHT },
	{ BTN_EAST, GP_A }, { BTN_SOUTH, GP_B }, { BTN_NORTH, GP_X }, { BTN_WEST, GP_Y },
	{ BTN_TL, GP_L1 }, { BTN_TR, GP_R1 }, { BTN_TL2, GP_L2 }, { BTN_TR2, GP_R2 },
	{ BTN_START, GP_F1 }, { BTN_SELECT, GP_F2 }, { BTN_THUMBL, GP_F3 }, { BTN_THUMBR, GP_F4 },
	{ BTN_Z, GP_F3 }, { BTN_MODE, GP_F6 },
	{ 0 }
};

static const struct evdev_axis_map ogu_left_axes[] = {
	{ ABS_X, GP_AXIS_LX, false }, { ABS_Y, GP_AXIS_LY, false },
	{ 0, GP_AXIS_COUNT, false }
};

static const struct evdev_axis_map ogu_right_axes[] = {
	{ ABS_RX, GP_AXIS_RX, false }, { ABS_RY, GP_AXIS_RY, false },
	{ 0, GP_AXIS_COUNT, false }
};

static const char *const ogu_compatible[] = {
	"hardkernel,odroid-go-ultra",
	NULL
};

const struct platform platform_ogu = {
	.name = "ogu",
	.compatible = ogu_compatible,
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
		{ &input_evdev, &(const struct evdev_params){ .name = "gpio-keys", .keys = ogu_keys } },
		{ &input_evdev, &(const struct evdev_params){
			.name = "adc-joystick-left", .axes = ogu_left_axes } },
		{ &input_evdev, &(const struct evdev_params){
			.name = "adc-joystick-right", .axes = ogu_right_axes } },
		{ &input_evdev, &(const struct evdev_params){ .name = "rk805 pwrkey", .keys = ogu_power_keys } },
#ifdef CONFIG_INPUT_HID
		/* the USB-A port */
		{ &input_hid, NULL },
#endif
#ifdef CONFIG_INPUT_IMU
		/* a motion sensor on the USB port: gyro aiming */
		{ &input_imu, IMU_PARAMS_PICO },
#endif
#ifdef CONFIG_INPUT_PAD
		/* pads on the USB port or over Bluetooth */
		{ &input_pad, &(const struct pad_params){ .keys = ogu_pad_keys } },
#endif
	},
#ifdef CONFIG_POWER
	/*
	 * RK818 (rk818_battery, SDK kernel patches). Its USB supply has no
	 * "online": charging comes from the battery status.
	 */
	.power = { &power_sysfs, &(const struct power_sysfs_params){
		.battery = "/sys/class/power_supply/rk818-battery" } },
#endif
#ifdef CONFIG_BACKLIGHT
	.backlight = { &backlight_sysfs, &(const struct backlight_sysfs_params){
		.path = "/sys/class/backlight/backlight", .min_percent = 5 } },
#endif
#ifdef CONFIG_AUDIO
	/* rk817 codec as on the OGA; its jack is not wired to it */
	.mixer = { &mixer_alsa, &(const struct mixer_alsa_params){
		.device = "/dev/snd/controlC0", .volume = "Master Playback Volume",
		.route = "Playback Mux", .route_speaker = "SPK", .route_headphones = "HP" } },
	/* the plug: gpio-keys "headphones" on GPIOAO_9 (SDK kernel patch),
	 * EV_SW SW_HEADPHONE_INSERT; a kernel without it: none, "Auto" is
	 * the speaker as before */
	.jack = { &jack_evdev, &(const struct jack_evdev_params){
		.dev_dir = "/dev/input", .sys_dir = "/sys/class/input" } },
#endif
#ifdef CONFIG_SOUND_FEEDBACK
	.pcm = { &pcm_alsa, &(const struct pcm_alsa_params){ .device = "/dev/snd/pcmC0D0p", .gain = AUDIO_HEADROOM } },
#endif
#ifdef CONFIG_WIFI
	/* no Wi-Fi of its own: a USB adapter, whenever it is plugged in */
	.wifi = { &wifi_wpa, &(const struct wifi_wpa_params){
		.ctrl = "/var/run/wpa_supplicant/wlan0" } },
#endif
#ifdef CONFIG_BLUETOOTH_BLUEZ
	/* no Bluetooth of its own either: a USB adapter brings bluetoothd */
	.bt = { &bt_bluez, &(const struct bt_bluez_params){ .agent = true } },
#endif
	.game_pcm = "/dev/snd/pcmC0D0p",
	.game_pcm_gain = AUDIO_HEADROOM,
	.game_alsa = "speaker",
	.game_opts = (const char *const[]){
		/* VCMI's screen is 854x600, squashed to 854x480; L1 shows it at 1:1 */
		"homm3.view=fit",
		/* Half-Life's buttons as the SDK's other shooters (the SDK's
		 * xash3d-fwgs package has the preset) */
		"halflife.gamepad=odroid_go_ultra_2",
		NULL },
	.quit_combo = GP_BIT(GP_F6),
	.poweroff = "/sbin/poweroff",	/* busybox: init runs rcK, then powers off */
	.reboot = "/sbin/reboot",	/* the same, then restarts (U-Boot reads the SD at 50 MHz) */
	/* the SDK's: suspend to idle, or with the setting on hibernate (RAM to
	 * the eMMC, off; the power key starts it and it resumes; without its
	 * swap file, or too big for it, suspend to idle) */
	.suspend = "/usr/sbin/pm-suspend",
	.hibernate = "/usr/sbin/pm-hibernate",
	.clock = "/usr/sbin/rtc-clock",
	.usb_disk = "/usr/sbin/usb-disk",
	.card_rw = "/usr/sbin/card-rw",
	/* 666 or 800 MHz: one unit reads memory wrong under DOOM 3 at 800 */
	.gpu_freq = "/usr/sbin/gpu-freq",
	/* 100, 90 or 85%: kept full on the charger a battery swells */
	.charge_limit = "/usr/sbin/charge-limit",
	/* the second unit is "ogu2" (the first one is not listed) */
	.unit = "/usr/sbin/unit",
	.config_path = "/etc/bare_app.conf",
	.battery_log = "/data/battery",
	.game_logs = "/data/logs",
	.report = "/usr/sbin/bare-report",
	.ab_state = "/usr/sbin/ab-state",
	.system_update = "/usr/sbin/system-update",
	.game_install = "/usr/bin/game-install",
	.game_install_lock = "/run/game-install.lock",
	.run_dir = "/run/bare_app",
	.recipes = "/games/recipes",
	.backup = "/usr/sbin/bare-backup",
	.web_pin = "/data/bare-web.pin",
	.web_service = "/etc/init.d/S43web",
	/* one memory lane trained at the edge of its eye (bit 42) */
	.ddr_calibrate = "/usr/sbin/ddr-calibrate",
	.ddr_tune = "/usr/sbin/ddr-tune",
	.look = "ogu",
	.card_dir = "/games",
	.data_dir = "/data",
};
