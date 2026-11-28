#include "action.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/msgq.h"

static struct msgq *q;

int action_init(void)
{
	q = msgq_new(sizeof(struct gui_action), 64);
	return q ? 0 : -1;
}

void action_deinit(void)
{
	struct gui_action a;

	/* actions never taken (posted as the program ends: a game's end, its
	 * folder for the backup) free their data */
	while (q && msgq_pop(q, &a))
		free(a.data);
	msgq_free(q);
	q = NULL;
}

void gui_action_post(enum gui_action_type type, int arg)
{
	struct gui_action a = { .type = type, .arg = arg };

	msgq_post(q, &a);
}

void gui_action_post_str(enum gui_action_type type, const char *str)
{
	struct gui_action a = { .type = type };

	snprintf(a.str, sizeof(a.str), "%s", str);
	msgq_post(q, &a);
}

void gui_action_post_str_arg(enum gui_action_type type, const char *str, int arg)
{
	struct gui_action a = { .type = type, .arg = arg };

	snprintf(a.str, sizeof(a.str), "%s", str);
	msgq_post(q, &a);
}

void gui_action_post_secret(enum gui_action_type type, const char *str, const char *secret)
{
	struct gui_action a = { .type = type };

	snprintf(a.str, sizeof(a.str), "%s", str);
	snprintf(a.secret, sizeof(a.secret), "%s", secret);
	msgq_post(q, &a);
	memset(&a, 0, sizeof(a));	/* the queue keeps its own copy */
}

void gui_action_post_data(enum gui_action_type type, int arg, void *data)
{
	struct gui_action a = { .type = type, .arg = arg, .data = data };

	if (!msgq_post(q, &a))
		free(data);
}

bool action_pop(struct gui_action *a)
{
	return msgq_pop(q, a);
}

int action_fd(void)
{
	return msgq_fd(q);
}

void action_ack(void)
{
	msgq_ack(q);
}

const char *action_name(enum gui_action_type type)
{
	switch (type) {
	case ACT_BACK:           return "back";
	case ACT_GAME_PLAYED:    return "game-played";
	case ACT_GAME_ACTIVE:    return "game-active";
	case ACT_SET_GAME_HINT:  return "set-game-hint";
	case ACT_SET_PAD_TRIGGERS: return "set-pad-triggers";
	case ACT_SET_CONTROL:    return "set-control";
	case ACT_RESET_CONTROLS: return "reset-controls";
	case ACT_SET_INVERT:     return "set-invert";
	case ACT_SET_GYRO:       return "set-gyro";
	case ACT_SET_STICK_SENS: return "set-stick-sens";
	case ACT_SET_FPS_LIMIT:  return "set-fps-limit";
	case ACT_SET_STREAM:     return "set-stream";
	case ACT_SET_HIBERNATE:  return "set-hibernate";
	case ACT_REBOOT:         return "reboot";
	case ACT_SET_LOCK_SCREEN: return "set-lock-screen";
	case ACT_GPU_TOP:        return "gpu-top";
	case ACT_SET_AUTO_SLEEP: return "set-auto-sleep";
	case ACT_SET_CLOCK:      return "set-clock";
	case ACT_SET_GPU_FREQ:   return "set-gpu-freq";
	case ACT_SET_CHARGE_LIMIT: return "set-charge-limit";
	case ACT_INPUT_DEVICES:  return "input-devices";
	case ACT_FILES:          return "files";
	case ACT_FILES_CANCEL:   return "files-cancel";
	case ACT_BT_ENABLE:      return "bt-enable";
	case ACT_BT_DISCOVER:    return "bt-discover";
	case ACT_BT_PAIR:        return "bt-pair";
	case ACT_BT_CONNECT:     return "bt-connect";
	case ACT_BT_DISCONNECT:  return "bt-disconnect";
	case ACT_BT_FORGET:      return "bt-forget";
	case ACT_BT_ANSWER:      return "bt-answer";
	case ACT_REPORT:         return "report";
	case ACT_GAME_HEAL:      return "game-heal";
	case ACT_UPDATE_SCAN:    return "update-scan";
	case ACT_UPDATE_INSTALL: return "update-install";
	case ACT_UPDATE_ROLLBACK: return "update-rollback";
	case ACT_INSTALL_SCAN:   return "install-scan";
	case ACT_INSTALL_GAME:   return "install-game";
	case ACT_INSTALL_REMOVE: return "install-remove";
	case ACT_MEMCAL_STATUS:  return "memcal-status";
	case ACT_MEMCAL_START:   return "memcal-start";
	case ACT_MEMCAL_STOP:    return "memcal-stop";
	case ACT_MEMCAL_SAVE:    return "memcal-save";
	case ACT_MEMCAL_DISCARD: return "memcal-discard";
	case ACT_MEMCAL_CLEAR:   return "memcal-clear";
	case ACT_GAME_ENDED:     return "game-ended";
	case ACT_IMPORT_SETTINGS: return "import-settings";
	case ACT_GAME_STATE:     return "game-state";
	case ACT_SET_AUTOBACKUP: return "set-autobackup";
	case ACT_WEB:            return "web";
	case ACT_SET_WEB_MODE:   return "set-web-mode";
	case ACT_SAVES_LIST:     return "saves-list";
	case ACT_SAVES_RESTORE:  return "saves-restore";
	case ACT_OPEN_SCREEN:    return "open-screen";
	case ACT_SET_BRIGHTNESS: return "set-brightness";
	case ACT_SET_LANG:       return "set-lang";
	case ACT_SET_VOLUME:     return "set-volume";
	case ACT_VOLUME_STEP:    return "volume-step";
	case ACT_SET_SINK_VOLUME: return "set-sink-volume";
	case ACT_SET_AUDIO_OUT:  return "set-audio-out";
	case ACT_WIFI_ENABLE:    return "wifi-enable";
	case ACT_WIFI_SCAN:      return "wifi-scan";
	case ACT_WIFI_ASK_KEY:   return "wifi-ask-key";
	case ACT_WIFI_CONNECT:   return "wifi-connect";
	case ACT_WIFI_FORGET:    return "wifi-forget";
	case ACT_QUIT:           return "quit";
	case ACT_POWER_OFF:      return "power-off";
	case ACT_SCREEN_OFF:     return "screen-off";
	case ACT_SUSPEND:        return "suspend";
	case ACT_USB_DISK:       return "usb-disk";
	case ACT_SYSMON:         return "sysmon";
	}
	return "?";
}
