/*
 * One-shot notifications from control to view ("battery low", "charger
 * connected"). Unlike the context they are never merged: each one is
 * delivered.
 */
#pragma once

#include <stdbool.h>

enum notify_kind {
	NOTIFY_BATTERY_LOW,	/* value = capacity */
	NOTIFY_CHARGER,		/* value = 1 connected, 0 disconnected */
	NOTIFY_SNAPSHOT,	/* debug: write a screenshot (handled by the view core) */
	NOTIFY_VOLUME,		/* value = NOTIFY_VOLUME_ARG(enum audio_sink, percent), after a
				   volume key: the level of the sink heard now */
	NOTIFY_WIFI_CONNECTED,	/* to the network the user picked */
	NOTIFY_WIFI_WRONG_KEY,
	NOTIFY_WIFI_FAILED,	/* the connection could not be started */
	NOTIFY_RESUMED,		/* after ACT_SUSPEND: value 0 woken up, -1 did not sleep */
	NOTIFY_QUIT_HOLD,	/* view core to backend: quit combo held, value = ms
				   until it quits; 0 released before */
	NOTIFY_POWER_HOLD,	/* the same for the power key and turning the device off */
	NOTIFY_GAME_ENDED,	/* view core to backend: the game in the layer has ended (closed,
				 * quit, crashed; in front or minimised): home shows its tile anew */
	NOTIFY_BT_PAIRED,	/* str = the device the user paired */
	NOTIFY_BT_FAILED,	/* value = NOTIFY_BT_FAIL(pairing, enum bt_error), str = the device */
	NOTIFY_BT_CONNECTED,	/* value = 1 connected, 0 disconnected; str = a paired device */
	NOTIFY_BT_IDLE,		/* str = a device disconnected for being left unused */
	NOTIFY_REPORT,		/* ACT_REPORT done: value = 1 saved on the games card (str
				   relative to it), 2 elsewhere (str: the path), 0 not */
	NOTIFY_GAMES_CHANGED,	/* view core to backend: the games' ini or layers changed (FIFO
				 * "reload"): home made again if it is on screen */
	NOTIFY_UPDATE_FAILED,	/* this start went back from an updated slot that did not come up */
	NOTIFY_GAME_HEAL,	/* ACT_GAME_HEAL done: value = enum game_heal_result, str = what
				   was put in place (the library's path, writable's value), cut */
	NOTIFY_WHERE,		/* tools (the FIFO's "where"): the screen and the focus said in the log */
	NOTIFY_NOTE,		/* tests (the FIFO's "note"): a message as the screens say one,
				   value = enum ui_note_tone, str = "text\tname" ("\n" a break) */
};

/* NOTIFY_VOLUME: which sink, its level */
#define NOTIFY_VOLUME_ARG(sink, percent) ((sink) << 8 | (percent))
#define NOTIFY_VOLUME_SINK(v) (((v) >> 8) & 0xff)
#define NOTIFY_VOLUME_PERCENT(v) ((v) & 0xff)

/* NOTIFY_BT_FAILED: a pairing (1) or a connection (0) the user asked for, and why */
#define NOTIFY_BT_FAIL(pairing, err) ((pairing) << 8 | (err))
#define NOTIFY_BT_FAIL_PAIRING(v) (((v) >> 8) & 1)
#define NOTIFY_BT_FAIL_ERROR(v) ((v) & 0xff)

struct gui_notify {
	enum notify_kind kind;
	int value;
	char str[512];		/* a name or a path (a report's: its whole length, B-2's review 13), "" none */
};

int notify_init(void);
void notify_deinit(void);

void gui_notify_post(enum notify_kind kind, int value);	/* any thread */
void gui_notify_post_str(enum notify_kind kind, int value, const char *str);
bool notify_pop(struct gui_notify *n);
int notify_fd(void);
void notify_ack(void);
