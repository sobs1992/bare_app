/*
 * control: the system side of the GUI (control thread). Modules are cut by
 * data domain (power, display, navigation...), not by widget: each one
 * listens to the system and writes its own context section. No toolkit
 * headers here.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gui/action.h"
#include "gui/ctx.h"

struct mainloop;
struct platform;

struct control_env {
	struct mainloop *ml;
	const struct platform *pf;
	const char *lang;	/* -L / BARE_APP_LANG, overrides the saved one */
};

struct control_ops {
	const char *name;
	int (*init)(const struct control_env *env);
	void (*on_action)(const struct gui_action *a);	/* may be NULL */
	void (*deinit)(void);				/* may be NULL */
};

int control_start(const struct control_env *env);
void control_stop(void);
/* The power-off command to run once everything has stopped, NULL: just exit */
const char *control_poweroff_cmd(void);

extern const struct control_ops ctl_app, ctl_nav, ctl_power, ctl_display, ctl_system, ctl_settings,
	ctl_audio, ctl_wifi, ctl_usb_disk, ctl_sysmon, ctl_files, ctl_tasks,
	ctl_battery, ctl_bt, ctl_report, ctl_heal, ctl_backup, ctl_state, ctl_web, ctl_update, ctl_install, ctl_memcal;

/* ctl_web: the rule that keeps the server of the device in a browser on or
 * off, one step of it every few seconds (and at once when the setting
 * changes). It is wanted on in WEB_MODE_ALWAYS, and in WEB_MODE_AUTO while
 * there is a reason (connected: a computer on the USB cable, an address on
 * Wi-Fi); START when wanted and not running (again no sooner than
 * WEB_RETRY_MS after the last START, unless the mode changed); STOP when not
 * wanted and running and not busy (a job of it runs): in WEB_MODE_OFF at
 * once, in WEB_MODE_AUTO once the reason has been gone WEB_STOP_DELAY_MS (a
 * cable plugged out and in again keeps it), at once after the mode changed */
#define WEB_STOP_DELAY_MS 10000
#define WEB_RETRY_MS 10000
enum web_step { WEB_STEP_NONE, WEB_STEP_START, WEB_STEP_STOP };
struct web_rule {
	int64_t lost_ms;	/* since when WEB_MODE_AUTO has had no reason, -1 it has one */
	int64_t start_ms;	/* the last START, -1 none since it was last unwanted */
	bool changed;		/* the mode changed since the last step */
};
void web_rule_init(struct web_rule *w);
void web_rule_changed(struct web_rule *w);	/* the mode was changed */
enum web_step web_rule_step(struct web_rule *w, enum web_mode mode, bool connected, bool running, bool busy,
			    int64_t now);

/* ctl_memcal: a memory calibration runs (/data is frozen meanwhile) */
bool memcal_running(void);
