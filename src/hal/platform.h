/*
 * A platform is pure data: which drivers to use and with which parameters.
 * Adding a board with known hardware means adding one table in
 * src/platforms/ and listing it in platform.c.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "core/input.h"
#include "hal.h"

#define PLATFORM_MAX_INPUTS 8
#define PLATFORM_MAX_DISPLAYS 2

struct hal_dev {
	const void *ops;	/* struct hal_*_ops matching the field */
	const void *params;	/* driver specific */
};

struct platform {
	const char *name;
	/* Device tree "compatible" strings this platform takes; NULL-terminated */
	const char *const *compatible;
	/* hal_display_ops, tried in order until one opens */
	struct hal_dev displays[PLATFORM_MAX_DISPLAYS];
	struct hal_dev inputs[PLATFORM_MAX_INPUTS];	/* hal_input_ops */
	struct hal_dev power;			/* hal_power_ops, optional */
	struct hal_dev backlight;		/* hal_backlight_ops, optional */
	struct hal_dev mixer;			/* hal_mixer_ops, optional */
	struct hal_dev jack;			/* hal_jack_ops, optional: the plug (with a mixer) */
	struct hal_dev pcm;			/* hal_pcm_ops, optional: interface sounds */
	/* ALSA PCM device games play to (bare_app_doom -pcm), NULL: games are silent */
	const char *game_pcm;
	/* The headroom of game_pcm's codec: what bare_app itself writes there
	 * (the games' sound passed on from the loopback by its route, Doom's)
	 * is scaled by it; 0: as it is. alsa-lib's games get the same from
	 * game_alsa below (and the system's "default") */
	float game_pcm_gain;
	/* alsa-lib's name of game_pcm for the games that play to it themselves
	 * (SDL, Xash3D, the media player): "<name>:CARD=<c>,DEV=<d>", a PCM of
	 * the board's /etc/asound.conf with the same headroom; NULL: plughw */
	const char *game_alsa;
	/* What the games should know of this board: "game.key=value" (homm3.view=fit),
	 * read by the games themselves (platform_opt()); NULL-terminated, may be NULL */
	const char *const *game_opts;
	struct hal_dev wifi;			/* hal_wifi_ops, optional */
	struct hal_dev bt;			/* hal_bt_ops, optional */
	/* GP_BIT() mask: pressing all of them quits the application */
	uint32_t quit_combo;
	/* Run after Quit in the menu has closed the application: turns the
	 * device off. NULL: Quit only quits (the quit combo always does). */
	const char *poweroff;
	/* Run instead to restart the device (the power menu's Restart). NULL:
	 * no such choice. */
	const char *reboot;
	/* Run for a short press of the power key: puts the device to sleep and
	 * returns once it has woken up. NULL: the key does nothing. */
	const char *suspend;
	/* Run instead of suspend when the hibernation setting is on (the
	 * default): the device sleeps turned off. NULL: no such setting. */
	const char *hibernate;
	/* Sets the date and time: "<cmd> set 'YYYY-MM-DD hh:mm'" (the SDK's
	 * /usr/sbin/rtc-clock, the battery-backed RTC too). NULL: only shown. */
	const char *clock;
	/* Shares the games partition as a USB disk: "<cmd> start|status|stop"
	 * (the SDK's /usr/sbin/usb-disk). NULL: no USB disk screen. */
	const char *usb_disk;
	/* The games card (/games, read-only) writable for a writer: "<cmd>
	 * begin PID", "<cmd> end PID" (one count of writers for every tool
	 * that writes on it; the SDK's /usr/sbin/card-rw). NULL: the file
	 * manager remounts the card itself. */
	const char *card_rw;
	/* The GPU's top clock, kept per device: "<cmd> list" (the MHz to choose
	 * from), "<cmd> get", "<cmd> set MHZ" (the SDK's /usr/sbin/gpu-freq).
	 * NULL: no such setting. */
	const char *gpu_freq;
	/* The level a charge of the battery ends at, kept per device: "<cmd>
	 * list" (the % to choose from), "<cmd> get", "<cmd> set PCT" (the
	 * SDK's /usr/sbin/charge-limit). NULL: no such setting. */
	const char *charge_limit;
	/* Tells units of one platform apart: "<cmd> label" prints this unit's
	 * name ("ogu2"; the SDK's /usr/sbin/unit, /etc/units), nothing for a
	 * unit not listed. Shown as the platform; the platform's name if none. */
	const char *unit;
	/* Writes a report for a bug report: "<cmd> [GAME]" prints the file's
	 * path (the SDK's /usr/sbin/bare-report). NULL: no reports. */
	const char *report;
	/* A/B system slots: "<ab_state> [version a|b]" says which runs and
	 * their versions, "<system_update> FILE" installs an update into the
	 * other one (the SDK's /usr/sbin/ab-state, /usr/sbin/system-update).
	 * NULL: no updates. */
	const char *ab_state;
	const char *system_update;
	/* The memory's read delays measured and corrected: "<ddr_calibrate>
	 * -p [-r]" measures (progress lines; -r goes on with an interrupted
	 * run), "-s" says if one was; "<ddr_tune> [set LINE|clear]" keeps the
	 * result for the boot loader (the SDK's /usr/sbin/ddr-calibrate,
	 * /usr/sbin/ddr-tune). NULL: none. */
	const char *ddr_calibrate;
	const char *ddr_tune;
	/* Installs the games copied onto the card: "<cmd> scan", "<cmd>
	 * install PATH ..." (the SDK's /usr/bin/game-install). NULL: none. */
	const char *game_install;
	/* Its lock (flock): held while it installs, removes or heals, and while
	 * the SDK's bare-web deletes a game; bare_app deletes a game's folder
	 * under it too. NULL: none. */
	const char *game_install_lock;
	/* What bare_app says of the games for the device's tools (games.json,
	 * the effective ini files: games/game.h game_run_dir()) and where the
	 * recipes' layers are (games/ini_layer.h). NULL: none. */
	const char *run_dir;
	const char *recipes;
	/* Copies of a game's saved games: "<cmd> auto FOLDER" after it ends
	 * (the SDK's /usr/sbin/bare-backup). NULL: none. */
	const char *backup;
	/* The PIN of the device in a browser from addresses other than its USB
	 * computer's (Wi-Fi; the SDK's bare-web reads it): six digits written
	 * there (mode 0600) when its settings screen first opens. NULL: none */
	const char *web_pin;
	/* Starts and stops that server: "<script> up" (whatever the mode the
	 * system started it by), "<script> stop" (the SDK's /etc/init.d/S43web,
	 * which at the start of the system starts it only when /data/bare-web.mode
	 * says "always"); bare_app keeps it on or off by the setting "web".
	 * NULL: the platform has none (no setting) */
	const char *web_service;
	/* settings file ("~/" = $HOME), NULL: nothing is kept between runs */
	const char *config_path;
	/* the battery's history ("~/" = $HOME): "<path>.hist", "<path>.procs"
	 * (services/battlog.h), NULL: kept in memory only */
	const char *battery_log;
	/* The games' launch logs ("~/" = $HOME): <dir>/<game>/1.log ..
	 * (games/game_log.h); NULL: a game prints to bare_app's stderr */
	const char *game_logs;
	/* The sticks' tune until the input test saves one (core/input.h),
	 * NULL: core/input's own default */
	const struct input_stick_tune *stick_tune;
	/* The device the controls screen draws: its description's name
	 * (src/gui/devices/<look>.ini: "ogu", "oga"); an external pad
	 * connected draws "pad"'s. NULL: "pad" */
	const char *look;
	/* Where the games card and the device's own memory for the games'
	 * saves are mounted (the settings' list of games: their space), NULL
	 * none (BARE_APP_CARD_DIR, BARE_APP_DATA_DIR instead: the tests) */
	const char *card_dir;
	const char *data_dir;
};

/* By name if given, otherwise by /proc/device-tree/compatible, otherwise "pc" */
const struct platform *platform_probe(const char *name);
void platform_list(void);
/* The value of "key=value" in pf->game_opts, NULL if it has none */
const char *platform_opt(const struct platform *pf, const char *key);
/* Board model from the device tree, "" if none */
const char *platform_model(void);
