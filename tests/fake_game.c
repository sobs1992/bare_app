/*
 * A game for the tests (tests/game_smoke.cmake): speaks game_ipc_client.h,
 * draws a frame of one colour 60 times a second (another colour while A
 * is held), says on stderr what it gets, ends with status 0 on B and 3 on
 * X, and when bare_app goes away. Y makes one frame 150 ms late (a hitch
 * for the frame time graph). L1 prints 2000 lines (400 KB: more than a
 * launch log keeps), R1 crashes (SIGSEGV), Select says what Wine says of
 * a crash and ends with 0 (as a Wine game does), Start says it and runs
 * on. While bare_app wants the game's own picture
 * (its stream plays) it gives one twice the frame's size.
 *
 * As the games closed by the player (tests/game_close.py): SIGTERM ends it
 * with 0 after writing "saved" into $FAKE_GAME_SAVE (a game saving its
 * settings as it ends); with FAKE_GAME_HANG=1 it does not answer SIGTERM
 * (a game that hangs: bare_app kills it); FAKE_GAME_CRASH_FRAMES=N makes it
 * crash by itself after N frames (only frames it ran: not while stopped).
 */
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <sys/prctl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/input.h"
#include "games/game_ipc_client.h"

static volatile sig_atomic_t terminated;

static void on_term(int sig)
{
	(void)sig;
	terminated = 1;
}

/* SIGTERM: what a game keeps of itself, then the end */
static int end_saving(void)
{
	const char *path = getenv("FAKE_GAME_SAVE");
	FILE *f = path && *path ? fopen(path, "w") : NULL;

	fprintf(stderr, "fake: SIGTERM, saving\n");
	if (f) {
		fputs("saved\n", f);
		fclose(f);
	}
	return 0;
}

static void fill(struct game_link *app, uint32_t colour)
{
	uint8_t *frame = game_link_frame(app);

	for (uint32_t y = 0; y < app->shm->height; y++) {
		uint32_t *row = (uint32_t *)(frame + (size_t)y * app->shm->stride);

		for (uint32_t x = 0; x < app->shm->width; x++)
			row[x] = colour;
	}
}

/* The game's own picture, twice the frame, while bare_app wants it */
static void full(struct game_link *app, uint32_t colour)
{
	static bool said;
	int w = (int)app->shm->width * 2, h = (int)app->shm->height * 2;
	uint32_t *pic;

	if (!game_link_full_wanted(app, w, h))
		return;
	pic = game_link_full(app);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			pic[(size_t)y * app->shm->full_width + (size_t)x] = colour;
	game_link_full_publish(app, w, h);
	if (!said)
		fprintf(stderr, "fake: its own picture, %dx%d\n", w, h);
	said = true;
}

int main(void)
{
	struct game_link app;
	struct game_msg m;
	bool a_held = false;
	int n;
	long frames = 0, crash = getenv("FAKE_GAME_CRASH_FRAMES") ? atol(getenv("FAKE_GAME_CRASH_FRAMES")) : 0;

	if (getenv("FAKE_GAME_HANG") && !strcmp(getenv("FAKE_GAME_HANG"), "1"))
		signal(SIGTERM, SIG_IGN);	/* hangs: only SIGKILL ends it */
	else
		signal(SIGTERM, on_term);

	if (game_link_open(&app, false) < 0) {
		fprintf(stderr, "fake: not started by bare_app\n");
		return 2;
	}
	fprintf(stderr, "fake: started, frames %ux%u\n", app.shm->width, app.shm->height);
	for (;;) {
		struct pollfd p = { .fd = GAME_IPC_SOCK, .events = POLLIN };

		poll(&p, 1, 16);
		if (terminated)
			return end_saving();
		if (crash && ++frames == crash) {
			fprintf(stderr, "fake: crashing by itself after %ld frames\n", frames);
			prctl(PR_SET_DUMPABLE, 0);
			signal(SIGSEGV, SIG_DFL);
			raise(SIGSEGV);
		}
		while ((n = game_link_recv(&m)) > 0) {
			if (m.type == GAME_MSG_AXIS) {
				fprintf(stderr, "fake: axis %d %d\n", m.code, m.value);
				continue;
			}
			if (m.type == GAME_MSG_MENU) {
				fprintf(stderr, "fake: menu\n");	/* bare_app's quick menu over it */
				continue;
			}
			if (m.type != GAME_MSG_BUTTON)
				continue;
			fprintf(stderr, "fake: button %d %s\n", m.code, m.pressed ? "down" : "up");
			if (m.code == GP_A)
				a_held = m.pressed;
			else if (m.code == GP_B && m.pressed)
				return 0;
			else if (m.code == GP_X && m.pressed)
				return 3;
			else if (m.code == GP_Y && m.pressed)
				usleep(150000);
			else if (m.code == GP_L1 && m.pressed)
				for (int i = 0; i < 2000; i++)
					fprintf(stderr, "fake: line %04d %0180d\n", i, 0);
			else if (m.code == GP_UP && m.pressed) {
				/* Wine's words of a library it did not find (errors.ini wine-missing-dll) */
				fprintf(stderr, "err:module:import_dll Library D3DX9_43.dll (which is needed by "
						"L\"D:\\\\fake\\\\game.exe\") not found\n"
						"err:module:loader_init Importing dlls for L\"D:\\\\fake\\\\game.exe\" "
						"failed, status c0000135\n");
				return 0;
			} else if (m.code == GP_START && m.pressed)
				fprintf(stderr, "wine: Unhandled page fault on read access to 00000000 at "
						"address 004A1234 (thread 0024), starting debugger...\n");
			else if (m.code == GP_SELECT && m.pressed) {
				fprintf(stderr, "wine: Unhandled page fault on read access to 00000000 at "
						"address 004A1234 (thread 0024), starting debugger...\n");
				return 0;
			} else if (m.code == GP_R1 && m.pressed) {
				prctl(PR_SET_DUMPABLE, 0);	/* at once: no core dump */
				signal(SIGSEGV, SIG_DFL);
				raise(SIGSEGV);
			}
		}
		if (n < 0) {
			fprintf(stderr, "fake: bare_app is gone\n");
			return 0;
		}
		fill(&app, a_held ? 0x00ff00 : 0x2040c0);
		full(&app, a_held ? 0x00ff00 : 0x2040c0);
		if (game_link_publish(&app) < 0)
			return 0;
	}
}
