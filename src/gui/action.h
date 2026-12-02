/*
 * Actions: the only way the view asks control to do something.
 * Posted from the view thread, executed in the control thread.
 */
#pragma once

#include <stdbool.h>

enum gui_action_type {
	ACT_BACK,		/* close the current screen */
	ACT_OPEN_SCREEN,	/* arg = enum screen_id */
	ACT_SET_BRIGHTNESS,	/* arg = percent */
	ACT_SET_LANG,		/* str = language code */
	ACT_SET_VOLUME,		/* arg = percent: the volume of the sink heard now */
	ACT_VOLUME_STEP,	/* arg = +/- percent (volume keys: shows the level), the same */
	ACT_SET_AUDIO_OUT,	/* arg = enum audio_output */
	ACT_WIFI_ENABLE,	/* arg = 1 on, 0 off */
	ACT_WIFI_SCAN,
	ACT_WIFI_ASK_KEY,	/* str = network the key screen is for */
	ACT_WIFI_CONNECT,	/* str = network, secret = key ("" none: open or saved) */
	ACT_WIFI_FORGET,	/* str = network */
	ACT_QUIT,
	ACT_POWER_OFF,		/* the power menu's Turn off: quits and turns the device off
				   if the platform can */
	ACT_REBOOT,		/* the power menu's Restart: quits and restarts the device
				   (platform reboot), quits without one */
	ACT_SET_LOCK_SCREEN,	/* arg = 1 the lock screen after waking up, 0 not */
	ACT_GPU_TOP,		/* arg = 1 the GPU held at its top clock (a game's gpu_top), 0 not */
	ACT_SET_AUTO_SLEEP,	/* arg = minutes without a press before sleep, 0 never */
	ACT_SCREEN_OFF,		/* arg = 1 backlight off (sleep, first stage), 0 back on */
	ACT_SUSPEND,		/* sleep until woken (control answers NOTIFY_RESUMED) */
	ACT_USB_DISK,		/* arg = 1 share the games partition again, 0 take it back */
	ACT_SYSMON,		/* arg = enum sysmon_mode (ctx.h) */
	ACT_GAME_PLAYED,	/* str = game_key() of the game that has just started */
	ACT_GAME_ACTIVE,	/* str = game_key() of the game running now, "" none: it
				 * ended, or it is minimised and stopped */
	ACT_SET_PAD_TRIGGERS,	/* arg = 1 the external pads' L1 <-> L2, R1 <-> R2, 0 as they are */
	ACT_SET_CONTROL,	/* str = game_key(), arg = ACT_CONTROL_ARG(button, for the game) */
	ACT_RESET_CONTROLS,	/* str = game_key(): its controls back to the default */
	ACT_SET_INVERT,		/* str = game_key(), arg = ACT_INVERT_ARG(axis, inverted) */
	ACT_SET_GYRO,		/* str = game_key(), arg = ACT_GYRO_ARG(on, sensitivity) */
	ACT_SET_STICK_SENS,	/* str = game_key(), arg = ACT_STICK_SENS_ARG(stick, percent) */
	ACT_SET_FPS_LIMIT,	/* str = game_key(), arg = its frames a second at most, 0 none,
				 * GAME_OPTION_DEFAULT the game's own */
	ACT_SET_STREAM,		/* arg = 1 stream the screen and the sound, 0 not */
	ACT_SET_HIBERNATE,	/* arg = 1 sleep by hibernating (platform hibernate), 0 not */
	ACT_SET_CLOCK,		/* str = "YYYY-MM-DD hh:mm": the date and time to set */
	ACT_SET_GPU_FREQ,	/* arg = MHz: the GPU's top clock (system.gpu.choices) */
	ACT_SET_CHARGE_LIMIT,	/* arg = %: the level a charge ends at (system.charge.choices) */
	ACT_INPUT_DEVICES,	/* arg = INPUT_DEV_* plugged in now (the view's drivers saw it) */
	ACT_FILES,		/* data = struct files_job (services/files.h): run it */
	ACT_FILES_CANCEL,	/* stop the files job that runs */
	ACT_BT_ENABLE,		/* arg = 1 on, 0 off */
	ACT_BT_DISCOVER,	/* arg = 1 look for devices (the screen is open), 0 stop */
	ACT_BT_PAIR,		/* str = address: pair, then connect */
	ACT_BT_CONNECT,		/* str = address of a paired device */
	ACT_BT_DISCONNECT,	/* str = address */
	ACT_BT_FORGET,		/* str = address: unpair */
	ACT_BT_ANSWER,		/* arg = 1 yes, 0 no: to the pairing request (bt.request) of the device str */
	ACT_SET_BT_IDLE,	/* arg = minutes unused before a pad or headphones are disconnected, 0 never */
	ACT_REPORT,		/* str = a game (its launch logs' name, game_log_name()), "" none:
				 * write a report for a bug report (ctl_report, NOTIFY_REPORT) */
	ACT_GAME_HEAL,		/* data = struct game_heal (games/game_errors.h): the platform's
				 * game-install heals the game (ctl_heal, NOTIFY_GAME_HEAL) */
	ACT_UPDATE_SCAN,	/* the slots' versions and the update files again (ctl_update) */
	ACT_UPDATE_INSTALL,	/* arg = update.files[] index, data = its path: install it into the other slot */
	ACT_UPDATE_ROLLBACK,	/* the other slot from the next start, then restart */
	ACT_INSTALL_SCAN,	/* what the card's install folder holds again (ctl_install) */
	ACT_INSTALL_GAME,	/* arg = INSTALL_ARG(entry, program or -1, replace), data = its path */
	ACT_INSTALL_REMOVE,	/* arg = install.entries[] index, data = its path: deleted from the install folder */
	ACT_MEMCAL_STATUS,	/* what is kept, an interrupted run (ctl_memcal) */
	ACT_MEMCAL_START,	/* arg = 1: go on with the interrupted run, 0: a new one */
	ACT_MEMCAL_STOP,	/* the run that goes on stopped (the memory as it was) */
	ACT_MEMCAL_SAVE,	/* the result kept (ddr-tune set); arg = 1: then restart */
	ACT_MEMCAL_DISCARD,	/* the result not kept: back to the start of the screen */
	ACT_MEMCAL_CLEAR,	/* no corrections from the next start on (ddr-tune clear) */
	ACT_GAME_ENDED,		/* data = the folder of the game that has ended (game_log_name(),
				 * a string): its saved games copied if they changed (ctl_backup) */
	ACT_IMPORT_SETTINGS,	/* data = the path of a file of "controls.<key>=", "options.<key>=",
				 * "game=<key>" lines: those games' controls and options
				 * replaced by the file's (ctl_settings); the file renamed
				 * FILE.taken, then removed (in) or renamed FILE.bad */
	ACT_GAME_STATE,		/* data = struct game_state of the game running (or the
				 * stream), once a second; NULL once both have ended:
				 * <run>/state.json (ctl_state) */
	ACT_SET_AUTOBACKUP,	/* arg = 1 a copy of a game's saves after it ends, 0 none */
	ACT_WEB,		/* arg = 0 the addresses again (and a PIN made if there is
				 * none), 1 a new PIN (ctl_web) */
	ACT_SAVES_LIST,		/* data = a game's folder (a string): its copies (ctl_backup) */
	ACT_SAVES_RESTORE,	/* data = struct saves_restore: the copy's data back */
	ACT_SET_WEB_MODE,	/* arg = enum web_mode: the server of the device in a
				 * browser always on, on with a computer or Wi-Fi, off (ctl_web) */
	ACT_SET_SINK_VOLUME,	/* arg = ACT_SINK_VOLUME_ARG(enum audio_sink, percent) */
};

/* ACT_SAVES_RESTORE */
struct saves_restore {
	char folder[128];	/* game_log_name() */
	char path[200];
};

/* ACT_GAME_STATE: what the view knows of the game running now, and of the
 * stream (stream/stream.h) */
struct game_state {
	char folder[128];	/* game_log_name(); "": no game runs (the stream does) */
	int pid;		/* its process (group) */
	int fps_x10;		/* frames a second * 10 over the last second, -1 unknown */
	bool minimized;
	bool stream;		/* the stream runs */
	int stream_viewers;	/* its players */
	int stream_kbps;	/* the bit rate it aims at */
	/* the game's sound goes into the loopback, so into the stream: it was
	 * started while the route ran (audio/route.h); false without a game */
	bool sound;
	int volume;		/* of the sink heard now (ctx audio), percent; -1 unknown */
	int sink;		/* enum audio_sink heard now */
};

/* ACT_SET_SINK_VOLUME: one sink's volume, heard now or not */
#define ACT_SINK_VOLUME_ARG(sink, percent) ((sink) << 8 | (percent))
#define ACT_SINK_VOLUME_SINK(arg) (((arg) >> 8) & 0xff)
#define ACT_SINK_VOLUME_PERCENT(arg) ((arg) & 0xff)

/* ACT_SET_CONTROL: button of the device, enum gp_button it is for the game (GP_NONE: none) */
#define ACT_CONTROL_ARG(from, to) ((from) | ((to) + 1) << 8)
#define ACT_CONTROL_FROM(arg) ((arg) & 0xff)
#define ACT_CONTROL_TO(arg) (((arg) >> 8) - 1)
/* ACT_SET_INVERT: enum gp_axis, the game gets it the other way round or not */
#define ACT_INVERT_ARG(axis, on) ((axis) | !!(on) << 8)
#define ACT_INVERT_AXIS(arg) ((arg) & 0xff)
#define ACT_INVERT_ON(arg) (((arg) >> 8) & 1)

/* ACT_SET_GYRO: GP_GYRO_GAME, 0 or 1; the sensitivity in tenths (0: as it was) */
#define ACT_GYRO_ARG(on, sens) (((on) + 2) | (sens) << 8)
#define ACT_GYRO_ON(arg) (((arg) & 0xff) - 2)
#define ACT_GYRO_SENS(arg) (((arg) >> 8) & 0xff)

/* ACT_SET_STICK_SENS: stick 0 the left one, its sensitivity for the game in percent */
#define ACT_STICK_SENS_ARG(stick, percent) ((stick) | (percent) << 8)
#define ACT_STICK_SENS_STICK(arg) ((arg) & 0xff)
#define ACT_STICK_SENS_PERCENT(arg) (((arg) >> 8) & 0xffff)

/* ACT_INSTALL_GAME: install.entries[entry], its exes[exe] for a game without a
 * recipe (-1 none), the game on the card replaced or not */
#define INSTALL_ARG(entry, exe, replace) ((entry) | ((exe) + 1) << 8 | !!(replace) << 16)
#define INSTALL_ARG_ENTRY(arg) ((arg) & 0xff)
#define INSTALL_ARG_EXE(arg) ((((arg) >> 8) & 0xff) - 1)
#define INSTALL_ARG_REPLACE(arg) (((arg) >> 16) & 1)

struct gui_action {
	enum gui_action_type type;
	int arg;
	char str[33];		/* a language code, a network name */
	char secret[64];	/* a Wi-Fi key: never logged */
	/* What does not fit above, one malloc() block: control frees it after
	 * every module has seen the action (a module keeps a copy) */
	void *data;
};

int action_init(void);
void action_deinit(void);

void gui_action_post(enum gui_action_type type, int arg);	/* any thread */
void gui_action_post_str(enum gui_action_type type, const char *str);
void gui_action_post_str_arg(enum gui_action_type type, const char *str, int arg);
void gui_action_post_secret(enum gui_action_type type, const char *str, const char *secret);
/* data: malloc()ed, control's from now on (freed also if the queue is full) */
void gui_action_post_data(enum gui_action_type type, int arg, void *data);
bool action_pop(struct gui_action *a);
int action_fd(void);
void action_ack(void);
const char *action_name(enum gui_action_type type);
