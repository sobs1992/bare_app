/*
 * GUI context: the only state shared by control and view.
 *
 * control writes it between ctx_lock() and ctx_unlock(changed sections);
 * the view thread is woken and takes a snapshot with ctx_snapshot(), so it
 * never reads the live copy. Several writes between two snapshots arrive
 * as one change with the latest values.
 *
 * Values only (no pointers) and meaning only (no colours, icons or
 * formatted text): presentation belongs to the view.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "core/remap.h"
#include "services/battlog.h"
#include "services/files.h"
#include "services/sysmon.h"
#include "services/tasks.h"

enum screen_id {
	SCREEN_HOME,
	SCREEN_INPUT_TEST,
	SCREEN_SETTINGS,
	SCREEN_LAYERS,
	SCREEN_GAME,		/* the game of view_game_selected() */
	SCREEN_WIFI,
	SCREEN_WIFI_KEY,	/* key for the network in wifi.asked */
	SCREEN_USB_DISK,	/* the games partition as a USB disk for the computer */
	SCREEN_CONTROLS,	/* the controls of the game of view_game_selected() */
	SCREEN_OPTIONS,		/* the options of the game of view_game_selected() */
	SCREEN_MOTION,		/* the motion sensor: its state, calibration */
	SCREEN_LIBRARY,		/* every game, a grid of covers (home shows HOME_GAMES) */
	SCREEN_FILES,		/* the file manager: two panels, a text editor */
	SCREEN_TASKS,		/* the task manager: threads, processes, loads */
	SCREEN_MEDIA,		/* the media viewer: the file of media_select() */
	SCREEN_BATTERY,		/* the battery: its history, the current, what drew it */
	SCREEN_BLUETOOTH,	/* Bluetooth: devices paired and nearby, pairing */
	SCREEN_UPDATE,		/* the system's version, updates into the other A/B slot */
	SCREEN_INSTALL,		/* games copied onto the card installed (game-install) */
	SCREEN_MEMCAL,		/* the memory calibration (ddr-calibrate, ddr-tune) */
	SCREEN_WEB,		/* the device in a browser: its addresses, the Wi-Fi PIN */
	SCREEN_COUNT
};

enum ctx_section {
	CTX_POWER	= 1u << 0,
	CTX_DISPLAY	= 1u << 1,
	CTX_NAV		= 1u << 2,
	CTX_SYSTEM	= 1u << 3,
	CTX_SETTINGS	= 1u << 4,
	CTX_AUDIO	= 1u << 5,
	CTX_WIFI	= 1u << 6,
	CTX_USB_DISK	= 1u << 7,
	CTX_SYSMON	= 1u << 8,
	CTX_INPUT	= 1u << 9,
	CTX_FILES	= 1u << 10,
	CTX_TASKS	= 1u << 11,
	CTX_BATTERY	= 1u << 12,
	CTX_BT		= 1u << 13,
	CTX_UPDATE	= 1u << 14,
	CTX_INSTALL	= 1u << 15,
	CTX_MEMCAL	= 1u << 16,
	CTX_WEB		= 1u << 17,
	CTX_SAVES	= 1u << 18,
	CTX_ALL		= 0xffffffffu,
};

#define NAV_DEPTH 8

/* A copy of a game's saved games (bare-backup copies FOLDER), the newest first */
#define SAVES_COPIES_MAX 8
struct saves_copy {
	char path[200];
	char date[20];		/* "YYYY-MM-DD_hh-mm-ss" */
	unsigned long long size;
	bool card;		/* on the games card, else in the device's memory */
	bool automatic;		/* made after the game ended */
};

enum saves_state {
	SAVES_IDLE,
	SAVES_LISTING,		/* bare-backup copies runs */
	SAVES_LISTED,		/* copies[] are the folder's */
	SAVES_RESTORING,	/* bare-backup restore runs */
	SAVES_RESTORED,
	SAVES_FAILED,		/* result says why */
};

/* A system update file found (ctl_update) */
#define UPDATE_FILES_MAX 8
#define UPDATE_BUILD_MAX 16
struct update_file {
	char path[256];
	char version[48];	/* its update.ini's VERSION: "<built> <SDK commit>" */
	char build[UPDATE_BUILD_MAX];	/* its BUILD: the build number ("478", "478-dirty"), "" none
					 * (made before build numbers) */
	int number;		/* that number, -1 none */
};
enum update_state { UPDATE_IDLE, UPDATE_RUNNING, UPDATE_DONE, UPDATE_FAILED };

/* What the card's install folder holds (ctl_install, game-install scan) */
#define INSTALL_ENTRIES_MAX 16
#define INSTALL_EXES_MAX 8
enum install_entry_state {
	INSTALL_NEW,		/* a game of a recipe, not on the card yet */
	INSTALL_THERE,		/* ...on the card already: replaced if asked */
	INSTALL_UNKNOWN,	/* no recipe: a Windows game, its program chosen */
	INSTALL_INSTALLER,	/* an .exe this device does not unpack (not Inno Setup) */
};
struct install_entry {
	char path[256];			/* the folder (or file) in the install folder */
	char recipe[32];		/* its games.manifest section, "" none */
	char title[96];			/* the game's name, or the folder's (Russian: 2 bytes a letter) */
	enum install_entry_state state;
	int n_exes;			/* UNKNOWN: its programs, the likeliest first */
	char exes[INSTALL_EXES_MAX][96];
	char needs[160];		/* files its recipe takes from a PC that are not
					 * in the card's redist folder: "A, B", "" none */
	bool installer;			/* an installer (GOG's setup_*.exe), unpacked first */
	int size_mb;			/* installer: what it unpacks */
};
enum install_state { INSTALL_IDLE, INSTALL_RUNNING, INSTALL_DONE, INSTALL_FAILED };
/* why an install failed (game-install's "fail CODE ARG"; result: ARG) */
enum install_fail {
	INSTALL_FAIL_OTHER,	/* result: game-install's own words */
	INSTALL_FAIL_GONE,	/* the folder or its program left the install folder */
	INSTALL_FAIL_UNKNOWN,	/* no recipe, no program chosen */
	INSTALL_FAIL_EXISTS,	/* result: the card's folder that is taken */
	INSTALL_FAIL_ROOM,	/* result: the MiB the game needs */
	INSTALL_FAIL_CARD,	/* the card cannot be written */
	INSTALL_FAIL_SETUP,	/* the installer could not be unpacked */
	INSTALL_FAIL_BUSY,	/* another install or removal runs (bare-web's) */
};
/* The memory calibration (ctl_memcal): the lanes its result moves */
#define MEMCAL_LANES_MAX 16
struct memcal_lane {
	int bit;		/* the bit of the 64-bit word the lane carries (odd beat) */
	int steps;		/* the correction, delay steps from what the start trained */
};
enum memcal_state { MEMCAL_IDLE, MEMCAL_RUNNING, MEMCAL_DONE, MEMCAL_SAVED, MEMCAL_FAILED };
/* The last run that did not end (ddr-calibrate -s) */
enum memcal_unfinished {
	MEMCAL_UNF_NONE,
	MEMCAL_UNF_THIS,	/* it was killed at this start */
	MEMCAL_UNF_BEFORE,	/* the device went down in it */
	MEMCAL_UNF_RUNNING,	/* one goes on that this application did not start */
};
#define WIFI_SSID_MAX 32
#define WIFI_MAX_NETS 16
#define RECENT_MAX 16		/* games the home screen remembers the order of */
#define SYS_CHOICES_MAX 4	/* values a struct sys_choice has to choose from */
#define CONTROLS_MAX 64		/* games with controls of their own */
#define GAME_OPTIONS_MAX 64	/* games with options of their own */
#define GAME_KEY_LEN 9		/* game_key() and its end */
#define BT_MAX_DEVS 16		/* devices the Bluetooth screen lists */
#define BT_ADDR_MAX 17		/* "AA:BB:CC:DD:EE:FF" */
#define BT_NAME_MAX 47
#define BT_CODE_MAX 16

/* Where the sound goes: the setting */
enum audio_output { AUDIO_OUT_AUTO, AUDIO_OUT_SPEAKER, AUDIO_OUT_HEADPHONES, AUDIO_OUT_COUNT };

/* Where the sound is heard now, each with a volume of its own (ctl_audio):
 * Bluetooth headphones while there are some, else the wired headphones
 * while the codec plays to them, else the speaker */
enum audio_sink { AUDIO_SINK_SPEAKER, AUDIO_SINK_HEADPHONES, AUDIO_SINK_BT, AUDIO_SINK_COUNT };

enum wifi_link { WIFI_OFF, WIFI_DISCONNECTED, WIFI_CONNECTING, WIFI_CONNECTED };

/* The server of the device in a browser (the setting "web", ctl_web): always
 * on, on while a computer is on the USB cable or Wi-Fi has an address, off */
enum web_mode { WEB_MODE_AUTO, WEB_MODE_ALWAYS, WEB_MODE_OFF, WEB_MODE_COUNT };

enum usb_disk_state {
	USB_DISK_OFF,		/* the games partition is on the device, the screen not open */
	USB_DISK_STARTING,	/* being given to the computer (a command runs) */
	USB_DISK_NO_HOST,	/* shared, but no computer on the cable */
	USB_DISK_SHARED,	/* the computer has it */
	USB_DISK_STOPPING,	/* being taken back (a command runs: the card checked) */
	USB_DISK_EJECTED,	/* the computer ejected it: back on the device */
	USB_DISK_BUSY,		/* not shared: a game has its files open */
	USB_DISK_FAILED,
	USB_DISK_GIVEN_BACK,	/* back on the device as the player asked: the screen closes */
	USB_DISK_STUCK,		/* taking it back failed (/games not mounted again): still
				 * the computer's as far as the device knows; A tries again */
};

/* What a Bluetooth device is, as it says */
enum bt_kind { BT_OTHER, BT_GAMEPAD, BT_KEYBOARD, BT_MOUSE, BT_HEADPHONES, BT_SPEAKER, BT_PHONE, BT_COMPUTER };
/* What is being done with it on the user's request */
enum bt_busy { BT_IDLE, BT_PAIRING, BT_CONNECTING, BT_DISCONNECTING };
/* What pairing asks of the user: nothing, type the code on the device
 * (a keyboard), or say whether the device shows the same code */
enum bt_ask { BT_ASK_NONE, BT_ASK_TYPE, BT_ASK_CONFIRM };
/* Why a pairing or a connection did not happen */
enum bt_error { BT_ERR_NONE, BT_ERR_NO_ANSWER, BT_ERR_REFUSED, BT_ERR_FAILED };

struct bt_dev {
	char addr[BT_ADDR_MAX + 1];
	char name[BT_NAME_MAX + 1];
	enum bt_kind kind;
	bool paired, connected;
	bool audio;		/* headphones, a speaker: plays sound */
	enum bt_busy busy;
	int battery;		/* percent, -1 unknown */
};

struct wifi_net {
	char ssid[WIFI_SSID_MAX + 1];
	int signal;		/* percent */
	bool secured;		/* needs a key */
	bool saved;		/* known: connects without asking */
};

/* A game's own controls (ACT_SET_CONTROL) */
struct game_controls {
	char game[GAME_KEY_LEN];	/* game_key() */
	struct gp_remap map;		/* never the default: then there is no entry */
};

/* A game's own options (its options screen): never all at the game's
 * default, then there is no entry */
#define GAME_OPTION_DEFAULT -1		/* an option the game's default */
struct game_options {
	char game[GAME_KEY_LEN];	/* game_key() */
	int fps_limit;			/* frames a second at most, 0 none (ACT_SET_FPS_LIMIT) */
};

/* ACT_SYSMON: what of the system monitor is over the screen */
enum sysmon_mode {
	SYSMON_HIDDEN,
	SYSMON_FULL,		/* everything */
	SYSMON_FRAMES,		/* only the frame time graph of the game shown */
};

/*
 * A value of the device a platform command chooses ("<cmd> list", "get",
 * "set N"): the value now (0 unknown), the ones to choose from (n < 2: no
 * choice).
 */
struct sys_choice {
	int now;
	int choices[SYS_CHOICES_MAX];
	int n;
};

struct gui_ctx {
	struct {
		bool available;		/* the platform has a battery driver */
		bool present;
		int capacity;		/* percent, -1 unknown */
		bool charging, full, online;
	} power;
	struct {
		bool has_backlight;
		int brightness;		/* percent */
	} display;
	struct {
		enum screen_id stack[NAV_DEPTH];
		int depth;		/* stack[depth - 1] is shown */
	} nav;
	struct {
		char platform[16];
		char model[64];
		bool can_hibernate;	/* the platform has a hibernate command */
		bool can_sleep;		/* ...a suspend command: the power key sleeps */
		bool can_set_clock;	/* ...a command setting the date and time */
		struct sys_choice gpu;		/* the GPU's top clock, MHz (platform gpu_freq) */
		struct sys_choice charge;	/* the level a charge ends at, % (platform charge_limit) */
	} system;
	struct {
		char lang[16];		/* UI language code, "en", "ru"... */
		/* game_key()s of the games played, the latest first, "," between */
		char recent[RECENT_MAX * 9];
		bool stream;		/* the screen and the sound over RTSP (the view runs it) */
		bool hibernate;		/* sleep by hibernating (system.can_hibernate) */
		bool lock_screen;	/* the lock screen after waking up */
		bool autobackup;	/* a copy of a game's saves after it ends (ctl_backup) */
		int auto_sleep;		/* minutes without a press before sleep, 0 never */
		/* the external pads' L1 <-> L2, R1 <-> R2 (the view gives it to
		 * core/input: input_set_pad_triggers_swapped()) */
		bool pad_triggers_swapped;
		int ncontrols;
		struct game_controls controls[CONTROLS_MAX];
		int noptions;
		struct game_options options[GAME_OPTIONS_MAX];
	} settings;
	struct {
		bool available;		/* the platform has a mixer */
		int volume;		/* percent of the sink heard now (levels[sink]), -1 unknown */
		enum audio_sink sink;	/* heard now: the volume keys set its level */
		int levels[AUDIO_SINK_COUNT];	/* each one's volume, percent; -1 unknown */
		bool can_route;		/* the output can be chosen */
		enum audio_output output;
		bool headphones;	/* the sound goes to the headphones now */
		bool has_jack, jack;	/* plug detection, headphones plugged in */
	} audio;
	struct {
		bool available;		/* the Wi-Fi daemon answers */
		bool enabled;		/* the setting */
		enum wifi_link link;
		char ssid[WIFI_SSID_MAX + 1];	/* connected or connecting to */
		char ip[16];		/* "" until DHCP gives one */
		bool scanning;
		int count;		/* networks in range, connected one first */
		struct wifi_net nets[WIFI_MAX_NETS];
		char asked[WIFI_SSID_MAX + 1];	/* the key screen asks for this one */
	} wifi;
	struct {
		bool available;		/* bluetoothd answers (it runs with an adapter) */
		bool adapter;		/* ...and has one */
		bool enabled;		/* the setting */
		bool powered, discovering;
		char name[BT_NAME_MAX + 1];	/* the adapter's, as others see it */
		char model[BT_NAME_MAX + 1];	/* the adapter itself (USB maker, product), "" unknown */
		int count;		/* devices: paired first, then the ones nearby */
		struct bt_dev devs[BT_MAX_DEVS];
		int connected;		/* of them connected */
		bool audio;		/* the games' sound goes to these headphones: */
		char audio_name[BT_NAME_MAX + 1];
		int idle_min;		/* the setting: pads, headphones unused this long disconnected, 0 never */
		struct {
			enum bt_ask ask;
			char addr[BT_ADDR_MAX + 1];
			char name[BT_NAME_MAX + 1];
			char code[BT_CODE_MAX + 1];
			int typed;	/* BT_ASK_TYPE: digits typed so far, -1 unknown */
		} request;
	} bt;
	struct {
		bool available;		/* the platform can share the games partition */
		enum usb_disk_state state;
		unsigned answered;	/* actions taken (ACT_USB_DISK, the screen opened)
					 * whose command has ended */
	} usb_disk;
	struct {
		bool available;		/* the platform has A/B slots and updates */
		char running;		/* the slot running: 'a', 'b', 0 not known */
		char version[48];	/* its system's version, "<built> <SDK commit>", "" not known */
		char build[UPDATE_BUILD_MAX];	/* its build number (BUILD= of its /etc/sdk-release), "" none */
		int number;		/* that number, -1 none */
		char other[48];		/* the other slot's system, "" none there */
		char other_build[UPDATE_BUILD_MAX];	/* ...its build number, "" none */
		bool last_failed;	/* this start went back from a slot that did not come up */
		int n_files;		/* update files found: by build number, newest first, those
					 * without one last */
		struct update_file files[UPDATE_FILES_MAX];
		unsigned seq;		/* scans done (ACT_UPDATE_SCAN) */
		enum update_state state;	/* of the install */
		int step, steps;	/* its step now */
		char step_name[16];	/* system-update's: check, verify, format, unpack, keep, boot */
		int percent;		/* of the unpacking, -1 none */
		char result[160];	/* the version installed, or what went wrong */
		char result_build[UPDATE_BUILD_MAX];	/* DONE: the build number installed, "" none */
	} update;
	struct {
		bool available;		/* the platform calibrates its memory (ddr_calibrate, ddr_tune) */
		unsigned seq;		/* status reads (ACT_MEMCAL_STATUS) */
		int kept;		/* lanes with a kept correction, -1 not known */
		bool kept_used;		/* ...and this start uses them (U-Boot applied them) */
		int unfinished;		/* parts an interrupted run did, 0 none */
		enum memcal_unfinished unfinished_kind;
		enum memcal_state state;
		int percent;		/* RUNNING: of the whole run */
		int percent_start;	/* RUNNING: its first percent (a run gone on with: past 0), -1 none yet */
		uint64_t started_ms;	/* RUNNING: now_ms() at its start */
		int n_lanes;		/* DONE: the lanes to correct */
		struct memcal_lane lanes[MEMCAL_LANES_MAX];
		char line[256];		/* DONE: ddr-tune's line, "" nothing to correct */
		char why[16];		/* FAILED: "trained", "lowering", "stopped", "killed", "busy", "save", "" other */
	} memcal;
	struct {
		bool available;		/* the platform installs games (game_install) */
		int n;			/* entries of the install folder */
		struct install_entry entries[INSTALL_ENTRIES_MAX];
		unsigned seq;		/* scans done (ACT_INSTALL_SCAN) */
		enum install_state state;	/* of the install */
		int step, steps;
		char step_name[16];	/* find, files, extras, cover, prepare, data, finish */
		char result[160];	/* the game's name, or what went wrong */
		enum install_fail fail;	/* FAILED: why */
		int percent;		/* of the unpacking of an installer, -1 none */
		bool removing;		/* the job deletes an entry (ACT_INSTALL_REMOVE) */
		int n_skipped;		/* files its recipe names that were not there */
		char skipped[256];	/* their names: "A, B" */
		bool prepare_failed;	/* its recipe's "run" step failed */
	} install;
	struct {
		bool available;		/* in this build */
		bool shown;		/* the monitor is over the screen (F5 held) */
		bool frames_only;	/* ...only the game's frame times of it */
		unsigned seq;		/* samples since it was shown; 0: none yet */
		uint64_t taken_ms;	/* now_ms() of the sample */
		struct sysmon_info info;
	} sysmon;
	struct {
		uint32_t devices;	/* INPUT_DEV_* plugged in (core/input.h) */
	} input;
	struct {
		bool available;		/* in this build */
		unsigned job;		/* jobs taken (ACT_FILES): the one progress is of */
		struct files_progress progress;
	} files;
	struct {
		bool available;		/* in this build */
		unsigned seq;		/* samples since the screen opened; 0: none yet */
		struct sysmon_info sys;	/* the cores, clocks, memory, temperatures */
		struct tasks_info tasks;	/* the threads and processes */
	} tasks;
	struct {
		bool available;		/* in this build, with a battery */
		unsigned seq;		/* readings since the screen opened; 0: none yet */
		struct battlog_info info;
	} battery;
	struct {
		bool available;		/* the platform has a PIN file (platform web_pin) */
		char pin[8];		/* six digits, "" none (could not be written: failed) */
		bool failed;		/* the PIN file could not be read or written */
		unsigned made;		/* ACT_WEB 1 ended (a new PIN asked for) */
		bool made_ok;		/* the last one written */
		char why[96];		/* else why not (strerror) */
		char cable[16];		/* the address on the USB cable (usb*), "" none */
		char wifi[16];		/* the address over Wi-Fi (wlan*), "" none */
		bool service;		/* the platform starts and stops the server (web_service) */
		enum web_mode mode;	/* the setting "web" */
		bool running;		/* the server runs (its pid file's process is alive) */
	} web;
	struct {
		bool available;		/* the platform makes copies (platform backup) */
		unsigned seq;		/* commands ended (ACT_SAVES_LIST, ACT_SAVES_RESTORE) */
		enum saves_state state;	/* of the command running, else the last one */
		bool restore;		/* that command is a restore, else copies */
		char folder[128];	/* the game the copies or the restore are of */
		/* a command asked for while another one runs is refused, the
		 * one running left as it is: busy_seq counts these, busy_folder
		 * is the last one's game (its own slot: an end of the one
		 * running never hides it) */
		unsigned busy_seq;
		char busy_folder[128];
		int n;			/* copies[] listed */
		struct saves_copy copies[SAVES_COPIES_MAX];
		char result[256];	/* SAVES_FAILED: why (bare-backup's words) */
	} saves;
};

int ctx_init(void);
void ctx_deinit(void);

/* control side */
struct gui_ctx *ctx_lock(void);
void ctx_unlock(uint32_t changed);

/* view side: copies the context if anything changed, returns the mask */
uint32_t ctx_snapshot(struct gui_ctx *snap);
int ctx_fd(void);		/* readable when there is something new */
void ctx_ack(void);

/* A game's controls, NULL: the default ones */
const struct gp_remap *ctx_controls(const struct gui_ctx *c, const char *game);
/* A game's frame limit, frames a second (0: none): its options', else
 * game_default (game_fps_limit()) */
int ctx_fps_limit(const struct gui_ctx *c, const char *game, int game_default);
/* Its options choose its frame limit: not the game's default */
bool ctx_fps_limit_own(const struct gui_ctx *c, const char *game);

/*
 * A command of ctx saves asked for by a screen (ACT_SAVES_LIST: want
 * SAVES_LISTING, ACT_SAVES_RESTORE: SAVES_RESTORING) and followed in the
 * ctx it sees (snapshots: several changes may come as one). Its answer is
 * the end of the command of its folder (seq >= w->seq, not running) or,
 * another one running, a refusal (busy_seq >= w->busy_seq, busy_folder
 * its folder). Refused: while that folder's own command runs, its end is
 * the answer (w->want becomes that one's); while another folder's runs it
 * waits; once none runs it is asked again.
 */
struct saves_wait {
	enum saves_state want;		/* SAVES_IDLE: none */
	unsigned seq, busy_seq;
	bool refused;
};
enum saves_step {
	SAVES_STEP_WAIT,	/* nothing yet (its own command runs) */
	SAVES_STEP_OTHER,	/* another folder's command runs: wait for it */
	SAVES_STEP_ASK,		/* refused and nothing runs now: ask again */
	SAVES_STEP_DONE,	/* c saves (state, restore, result, copies) is its end */
};
/* w waits for the answer to want (asked now, or the folder's command that
 * runs: c saves.state) */
void saves_wait_begin(struct saves_wait *w, const struct gui_ctx *c, enum saves_state want);
/* What c says of it; DONE leaves w->want SAVES_IDLE */
enum saves_step saves_wait_step(struct saves_wait *w, const struct gui_ctx *c, const char *folder);

static inline enum screen_id ctx_screen(const struct gui_ctx *c)
{
	return c->nav.depth > 0 ? c->nav.stack[c->nav.depth - 1] : SCREEN_HOME;
}
