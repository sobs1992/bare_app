/*
 * Commands for tests and tools: lines written to a FIFO, $BARE_APP_CTL or
 * /tmp/bare_app.ctl, read by the view thread (the SDK's scripts start the
 * games of a device over ssh this way, without going through the menu):
 *   launch WHAT     start the game WHAT names (game_find(): a directory's
 *                   name such as monkey2, a title, a key); a minimised
 *                   game is closed first, a game in front is refused
 *   quit-game       close the game in front, or the minimised one, as the
 *                   player does (view_game_close())
 *   options WHAT    open the options of the game WHAT names (as Y on its
 *                   tile)
 *   back            what B does on a screen: back one screen
 *   open SCREEN     open settings, wifi, bluetooth, battery, files, tasks,
 *                   update (system updates), install (games of the card's
 *                   install folder), input (the input test), memcal, web
 *                   or usb-disk (as home's round button: the card given to
 *                   the computer) over the one shown
 *   press NAME      a button of the device held down, as its driver
 *   release NAME    reports it (gp_button_name(): a, l2, f1, up...): a
 *                   test's press for exactly as long as it wants (writing
 *                   into gpio-keys-polled's evdev device lasts only until
 *                   its next poll, 16 ms, which reports the real button)
 *   reload [FOLDER] the games' ini and their recipes' layers read again
 *                   (of the game in FOLDER, a directory's name, or all):
 *                   the effective ini files (<run>/ini) and games.json
 *                   written anew, home built again if it is on screen
 *                   (which reads every game's ini again: its tiles)
 *   import-settings FILE  the "controls.<key>=", "options.<key>=" lines
 *                   of FILE (as in bare_app.conf; "game=<key>" names a game
 *                   with none of them) replace those games' own controls
 *                   and options; the settings file is written by bare_app.
 *                   FILE is renamed FILE.taken first (the writer takes it
 *                   back by removing FILE), FILE.taken removed once the
 *                   settings are in, renamed FILE.bad if they cannot be
 *   wifi-key SSID   the key screen for the network SSID (as A on its row
 *                   of a new secured one): screenshots of the keyboard
 *                   without a row that might be an open network
 *   notify KIND VALUE [TEXT]  a notification as control posts it
 *                   (gui/notify.h; KIND: battery-low, charger, volume,
 *                   wifi-joined, wifi-wrong-key, wifi-failed, bt-paired,
 *                   bt-connected, bt-failed, report, update-failed): the
 *                   tests and the screenshots of each kind
 *   where           the screen shown and the focus said in the log at the
 *                   info level ("where: screen 3, focus 2/9 \"Wi-Fi\", dialog
 *                   0, quick menu 0"): a tool that takes screenshots of the
 *                   device checks it reached what it wanted
 *   note TONE TEXT[<TAB>NAME]  a message on the notification's plate as a
 *                   screen says one (TONE: info, ok, warn; "\n" in TEXT a
 *                   break; NAME somebody else's, where TEXT says %s, else
 *                   under it): the tests of every message's words
 *   stream on|off   the stream (rtsp://, and /live.ts for the web
 *                   service) for a while without the setting `stream`
 *                   written: on starts it, it stops after a minute
 *                   without a player; off stops it once nobody plays
 *                   (stream/session.h). The setting on: nothing changes.
 * Windows games take their own commands: bare_app_wine's CTL_PATH.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "view_priv.h"
#include "core/input.h"
#include "core/log.h"
#include "core/mainloop.h"
#include "games/game.h"
#include "gui/action.h"
#include "gui/notify.h"

#define TAG "ctl"
#define CTL_DEFAULT "/tmp/bare_app.ctl"

static int ctl_fd = -1;
static char ctl_path[256];
static char buf[1024];
static size_t len;

static void launch(const char *what)
{
#ifdef CONFIG_GAMES
	struct game_ref g;

	if (!game_find(what, &g)) {
		LOGW(TAG, "launch %s: no such game", what);
		return;
	}
	if (view_game_in_front()) {
		LOGW(TAG, "launch %s: a game is in front (quit-game first)", what);
		return;
	}
	if (view_video_minimized() != VIDEO_NONE)
		view_game_close();	/* the minimised game */
	LOGI(TAG, "launch %s: %s", what, game_title(g));
	view_game_select(g);
	gui_action_post(ACT_OPEN_SCREEN, SCREEN_GAME);
#else
	LOGW(TAG, "launch %s: no games in this build", what);
#endif
}

static void options(const char *what)
{
#ifdef CONFIG_GAMES
	struct game_ref g;

	if (!game_find(what, &g)) {
		LOGW(TAG, "options %s: no such game", what);
		return;
	}
	if (view_game_in_front()) {
		LOGW(TAG, "options %s: a game is in front", what);
		return;
	}
	view_game_select(g);
	gui_action_post(ACT_OPEN_SCREEN, SCREEN_OPTIONS);
#else
	LOGW(TAG, "options %s: no games in this build", what);
#endif
}

/* reload [FOLDER]: what does not renumber the entries (a screen may hold
 * one) here, the scan itself when home is built again */
void view_games_reload(const char *folder)
{
#ifdef CONFIG_GAMES
	int done = 0;

	for (const struct game_def *const *g = games; *g; g++) {
		int n = game_entries(*g, false);

		for (int e = 0; e < n && (*g)->layer; e++) {
			struct game_ref r = { *g, e };
			char name[128];

			if (folder && strcmp(game_log_name(r, name, sizeof(name)), folder))
				continue;
			(*g)->layer(e, true, NULL, 0);
			done++;
		}
	}
	if (folder && !done)
		LOGW(TAG, "reload %s: no such game with an ini", folder);
	else
		LOGI(TAG, "reload %s: %d games", folder ? folder : "(all)", done);
	view_games_publish();
	view_notify_backend(NOTIFY_GAMES_CHANGED, 0);
#else
	(void)folder;
#endif
}

static void import_settings(const char *file)
{
	char *data;

	if (file[0] != '/' || access(file, R_OK) < 0) {
		LOGW(TAG, "import-settings %s: %s", file, file[0] != '/' ? "not a full path" : strerror(errno));
		return;
	}
	data = strdup(file);
	if (data)
		gui_action_post_data(ACT_IMPORT_SETTINGS, 0, data);
}

/* A screen "open" names, -1 if none */
static int screen_by_name(const char *name)
{
	static const struct { const char *name; enum screen_id id; } screens[] = {
		{ "settings", SCREEN_SETTINGS }, { "wifi", SCREEN_WIFI }, { "bluetooth", SCREEN_BLUETOOTH },
		{ "battery", SCREEN_BATTERY }, { "files", SCREEN_FILES }, { "tasks", SCREEN_TASKS },
		{ "input", SCREEN_INPUT_TEST }, { "update", SCREEN_UPDATE }, { "install", SCREEN_INSTALL },
		{ "memcal", SCREEN_MEMCAL }, { "web", SCREEN_WEB },
#ifdef CONFIG_SCREEN_USB_DISK
		{ "usb-disk", SCREEN_USB_DISK },
#endif
	};
	size_t i;

	for (i = 0; i < sizeof(screens) / sizeof(screens[0]); i++)
		if (!strcmp(screens[i].name, name))
			return (int)screens[i].id;
	return -1;
}

/* a button by its name (gp_button_name()), -1 if none */
static int button_by_name(const char *name)
{
	int b;

	for (b = 0; b < GP_COUNT; b++)
		if (gp_button_name(b) && !strcmp(gp_button_name(b), name))
			return b;
	return -1;
}

/* "notify KIND VALUE [TEXT]" */
static void notify(char *arg)
{
	static const struct {
		const char *name;
		enum notify_kind kind;
	} kinds[] = {
		{ "battery-low", NOTIFY_BATTERY_LOW }, { "charger", NOTIFY_CHARGER }, { "volume", NOTIFY_VOLUME },
		{ "wifi-joined", NOTIFY_WIFI_CONNECTED }, { "wifi-wrong-key", NOTIFY_WIFI_WRONG_KEY },
		{ "wifi-failed", NOTIFY_WIFI_FAILED }, { "bt-paired", NOTIFY_BT_PAIRED },
		{ "bt-connected", NOTIFY_BT_CONNECTED }, { "bt-failed", NOTIFY_BT_FAILED },
		{ "bt-idle", NOTIFY_BT_IDLE },
		{ "report", NOTIFY_REPORT }, { "update-failed", NOTIFY_UPDATE_FAILED },
	};
	char *value = strchr(arg, ' '), *text = NULL;

	if (value) {
		*value++ = '\0';
		text = strchr(value, ' ');
		if (text)
			*text++ = '\0';
	}
	for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
		if (!strcmp(arg, kinds[i].name)) {
			gui_notify_post_str(kinds[i].kind, value ? atoi(value) : 0, text ? text : "");
			return;
		}
	LOGW(TAG, "notify %s?", arg);
}

/* "note TONE TEXT[\tNAME]" */
static void note(char *arg)
{
	char *text = strchr(arg, ' ');
	int tone;

	if (!text)
		return;
	*text++ = '\0';
	tone = !strcmp(arg, "warn") ? 2 : !strcmp(arg, "ok") ? 1 : 0;
	/* "\n" written as two characters: the break */
	for (char *r = text, *w = text;; r++) {
		if (r[0] == '\\' && r[1] == 'n') {
			*w++ = '\n';
			r++;
		} else if (!(*w++ = *r)) {
			break;
		}
	}
	gui_notify_post_str(NOTIFY_NOTE, tone, text);
}

static void line(char *l)
{
	char *arg = strchr(l, ' ');

	if (arg)
		*arg++ = '\0';
	if (!strcmp(l, "launch") && arg && *arg) {
		launch(arg);
	} else if (!strcmp(l, "options") && arg && *arg) {
		options(arg);
	} else if (!strcmp(l, "quit-game")) {
		view_game_close();
	} else if (!strcmp(l, "reload")) {
		view_games_reload(arg && *arg ? arg : NULL);
	} else if (!strcmp(l, "import-settings") && arg && *arg) {
		import_settings(arg);
	} else if (!strcmp(l, "stream") && arg && (!strcmp(arg, "on") || !strcmp(arg, "off"))) {
		view_stream_ask(!strcmp(arg, "on"));
	} else if (!strcmp(l, "wifi-key") && arg && *arg) {
		gui_action_post_str(ACT_WIFI_ASK_KEY, arg);
		gui_action_post(ACT_OPEN_SCREEN, SCREEN_WIFI_KEY);
	} else if (!strcmp(l, "notify") && arg && *arg) {
		notify(arg);
	} else if (!strcmp(l, "where")) {
		gui_notify_post(NOTIFY_WHERE, 0);
	} else if (!strcmp(l, "note") && arg && *arg) {
		note(arg);
	} else if (!strcmp(l, "back")) {
		gui_action_post(ACT_BACK, 0);
	} else if (!strcmp(l, "open") && arg && screen_by_name(arg) >= 0) {
		gui_action_post(ACT_OPEN_SCREEN, screen_by_name(arg));
	} else if ((!strcmp(l, "press") || !strcmp(l, "release")) && arg) {
		int b = button_by_name(arg);

		if (b < 0)
			LOGW(TAG, "%s %s: no such button", l, arg);
		else
			input_report_button((enum gp_button)b, l[0] == 'p');
	} else if (*l) {
		LOGW(TAG, "%s?", l);
	}
}

static void on_ctl(int fd, short revents, void *ud)
{
	ssize_t n;
	char *nl;

	(void)revents;
	(void)ud;
	while ((n = read(fd, buf + len, sizeof(buf) - 1 - len)) > 0) {
		len += (size_t)n;
		buf[len] = '\0';
		while ((nl = strchr(buf, '\n'))) {
			*nl = '\0';
			line(buf);
			len -= (size_t)(nl + 1 - buf);
			memmove(buf, nl + 1, len + 1);
		}
		if (len == sizeof(buf) - 1)
			len = 0;	/* a line too long: dropped */
	}
}

void view_ctl_open(struct mainloop *ml)
{
	const char *path = getenv("BARE_APP_CTL");

	snprintf(ctl_path, sizeof(ctl_path), "%s", path && *path ? path : CTL_DEFAULT);
	unlink(ctl_path);
	if (mkfifo(ctl_path, 0600) < 0) {
		LOGW(TAG, "%s: %s", ctl_path, strerror(errno));
		return;
	}
	/* read and write: no end of file when a writer closes it */
	ctl_fd = open(ctl_path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (ctl_fd < 0) {
		LOGW(TAG, "%s: %s", ctl_path, strerror(errno));
		unlink(ctl_path);
		return;
	}
	mainloop_add_fd(ml, ctl_fd, POLLIN, on_ctl, NULL);
}

void view_ctl_close(void)
{
	if (ctl_fd < 0)
		return;
	close(ctl_fd);
	unlink(ctl_path);
	ctl_fd = -1;
}
