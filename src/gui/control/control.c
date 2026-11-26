#include "control.h"

#include <poll.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/mainloop.h"
#include "core/util.h"

#define TAG "control"

static const struct control_ops *const modules[] = {
	&ctl_app, &ctl_nav, &ctl_system, &ctl_settings,
#ifdef CONFIG_SCREEN_BATTERY
	/* after ctl_nav and ctl_system (the clock set), before ctl_power: closes
	 * its interval before ACT_SUSPEND puts the device to sleep */
	&ctl_battery,
#endif
	&ctl_power, &ctl_display, &ctl_audio, &ctl_wifi,
#ifdef CONFIG_BLUETOOTH
	&ctl_bt,
#endif
#ifdef CONFIG_SCREEN_USB_DISK
	&ctl_usb_disk,	/* after ctl_nav: sees the screen ACT_BACK left */
#endif
#ifdef CONFIG_SYSMON
	&ctl_sysmon,
#endif
#ifdef CONFIG_SCREEN_FILES
	&ctl_files,
#endif
#ifdef CONFIG_SCREEN_TASKS
	&ctl_tasks,	/* after ctl_nav: sees the screen an action left */
#endif
#ifdef CONFIG_GAMES
	&ctl_report,
	&ctl_heal,
	&ctl_backup,
	&ctl_state,
	&ctl_web,	/* game_setting(): with the games' code */
#endif
	&ctl_update,
	&ctl_install,
	&ctl_memcal,
};

static struct mainloop *loop;

static void on_actions(int fd, short revents, void *ud)
{
	struct gui_action a;
	size_t i;

	(void)fd;
	(void)revents;
	(void)ud;
	action_ack();
	while (action_pop(&a)) {
		LOGD(TAG, "action %s %d", action_name(a.type), a.arg);
		for (i = 0; i < ARRAY_SIZE(modules); i++)
			if (modules[i]->on_action)
				modules[i]->on_action(&a);
		free(a.data);	/* modules keep copies of what they need */
	}
	memset(&a, 0, sizeof(a));	/* may hold a Wi-Fi key */
}

int control_start(const struct control_env *env)
{
	size_t i;

	loop = env->ml;
	for (i = 0; i < ARRAY_SIZE(modules); i++)
		if (modules[i]->init(env) < 0) {
			LOGE(TAG, "%s failed to start", modules[i]->name);
			return -1;
		}
	return mainloop_add_fd(loop, action_fd(), POLLIN, on_actions, NULL);
}

void control_stop(void)
{
	size_t i = ARRAY_SIZE(modules);

	mainloop_remove_fd(loop, action_fd());
	while (i--)
		if (modules[i]->deinit)
			modules[i]->deinit();
}
