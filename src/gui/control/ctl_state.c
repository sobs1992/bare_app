/*
 * The game running now, for tools beside bare_app (the web service's check
 * of a game, docs/web-service-plan.md stage 5): <run>/state.json
 * (game_run_dir(); none: nothing written). The view sends ACT_GAME_STATE
 * once a second while a game runs (its frames a second, as the system
 * monitor's FPS row counts them) and once when it has ended; here the
 * readings of services/sysmon.c are added (the game's CPU, memory, GPU)
 * and the file is written anew, atomically:
 *   {"running": "<folder>"|null, "pid": N, "minimized": bool,
 *    "fps": F|null, "cpu_pct": N|null, "cpu_total": N|null, "gpu_pct": N|null,
 *    "gpu_mhz": N, "mem_mb": N|null, "mem_used_mb": N,
 *    "audio": {"sink": "speaker"|"headphones"|"bt", "volume": N|null},
 *    "stream": {"running": bool, "viewers": N, "kbps": N, "sound": bool},
 *    "time": <epoch s>}
 * cpu_pct is of one CPU (a game's threads and processes add up), null
 * while unknown (the first second). The readings are taken only while a
 * game runs: nothing is read otherwise. While the stream runs the file is
 * written once a second as well, "running": null without a game.
 * "sound": the game's sound goes into the stream (it was started while the
 * sound's route ran: audio/route.h), false without a game. "audio": where
 * the sound is heard now and its volume (each sink has its own: ctl_audio),
 * null while unknown (no mixer).
 */
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "control.h"
#include "core/log.h"
#include "core/util.h"
#include "games/game.h"
#include "gui/ctx.h"
#include "services/sysmon.h"

#define TAG "state"

static struct sysmon *mon;

static void json_text(FILE *f, const char *s)
{
	fputc('"', f);
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;

		if (c == '"' || c == '\\')
			fprintf(f, "\\%c", c);
		else if (c < 0x20)
			fprintf(f, "\\u%04x", c);
		else
			fputc(c, f);
	}
	fputc('"', f);
}

static void json_int(FILE *f, const char *name, int v, bool known)
{
	if (known)
		fprintf(f, ", \"%s\": %d", name, v);
	else
		fprintf(f, ", \"%s\": null", name);
}

/* ctx.h's enum audio_sink, as the site reads it */
static const char *sink_name(int sink)
{
	static const char *const names[AUDIO_SINK_COUNT] = {
		[AUDIO_SINK_SPEAKER] = "speaker", [AUDIO_SINK_HEADPHONES] = "headphones", [AUDIO_SINK_BT] = "bt",
	};

	return sink >= 0 && sink < AUDIO_SINK_COUNT ? names[sink] : names[AUDIO_SINK_SPEAKER];
}

/* The game's readings: its process group's entry of sysmon (pid), else
 * the first game there */
static const struct sysmon_proc *game_proc_of(const struct sysmon_info *in, int pid)
{
	const struct sysmon_proc *any = NULL;

	for (int i = 0; i < in->nprocs; i++) {
		if (in->procs[i].self)
			continue;
		if (in->procs[i].pid == pid)
			return &in->procs[i];
		if (!any)
			any = &in->procs[i];
	}
	return any;
}

static void write_state(const struct game_state *st)
{
	char path[PATH_MAX], tmp[PATH_MAX + 16];
	const char *run = game_run_dir();
	struct sysmon_info in;
	const struct sysmon_proc *p = NULL;
	bool have = false, game = st && st->folder[0];
	FILE *f;
	int bad;

	if (!run || !*run || snprintf(path, sizeof(path), "%s/state.json", run) >= (int)sizeof(path))
		return;
	if (game && !mon)
		mon = sysmon_open(NULL);
	if (game && mon) {
		sysmon_sample(mon, now_ms(), &in);
		p = game_proc_of(&in, st->pid);
		have = true;
	}
	if (mkdir(run, 0755) < 0 && errno != EEXIST)
		return;
	snprintf(tmp, sizeof(tmp), "%s.tmp%d", path, (int)getpid());
	f = fopen(tmp, "w");
	if (!f) {
		LOGW(TAG, "%s: %s", tmp, strerror(errno));
		return;
	}
	fputs("{\"running\": ", f);
	if (game) {
		json_text(f, st->folder);
		fprintf(f, ", \"pid\": %d, \"minimized\": %s", st->pid, st->minimized ? "true" : "false");
		if (st->fps_x10 >= 0)
			fprintf(f, ", \"fps\": %d.%d", st->fps_x10 / 10, st->fps_x10 % 10);
		else
			fputs(", \"fps\": null", f);
	} else {
		fputs("null, \"pid\": 0, \"minimized\": false, \"fps\": null", f);
	}
	json_int(f, "cpu_pct", p ? p->cpu : 0, p && p->cpu >= 0);
	json_int(f, "cpu_total", have ? in.cpu_total : 0, have && in.cpu_total >= 0);
	json_int(f, "gpu_pct", p ? p->gpu : 0, p && p->gpu >= 0);
	json_int(f, "gpu_mhz", have ? in.gpu_mhz : 0, have);
	json_int(f, "mem_mb", p ? (int)p->rss_mb : 0, p != NULL);
	json_int(f, "mem_used_mb", have ? (int)in.mem_used_mb : 0, have);
	fprintf(f, ", \"audio\": {\"sink\": \"%s\"", st ? sink_name(st->sink) : sink_name(0));
	json_int(f, "volume", st ? st->volume : 0, st && st->volume >= 0);
	fputc('}', f);
	fprintf(f, ", \"stream\": {\"running\": %s, \"viewers\": %d, \"kbps\": %d",
		st && st->stream ? "true" : "false", st && st->stream ? st->stream_viewers : 0,
		st && st->stream ? st->stream_kbps : 0);
	fprintf(f, ", \"sound\": %s}", game && st->sound ? "true" : "false");
	fprintf(f, ", \"time\": %lld}\n", (long long)time(NULL));
	bad = ferror(f);
	if (fclose(f) != 0 || bad || rename(tmp, path) < 0) {
		LOGW(TAG, "%s: %s", path, strerror(errno ? errno : EIO));
		unlink(tmp);
	}
}

static void state_action(const struct gui_action *a)
{
	const struct game_state *st = a->data;

	if (a->type != ACT_GAME_STATE)
		return;
	write_state(st);
	if ((!st || !st->folder[0]) && mon) {	/* the game has ended: nothing to read until the next */
		sysmon_close(mon);
		mon = NULL;
	}
}

static int state_init(const struct control_env *env)
{
	(void)env;
	return 0;
}

static void state_deinit(void)
{
	if (mon)
		sysmon_close(mon);
	mon = NULL;
}

const struct control_ops ctl_state = {
	.name = "state",
	.init = state_init,
	.on_action = state_action,
	.deinit = state_deinit,
};
