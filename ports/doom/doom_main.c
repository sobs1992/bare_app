/*
 * bare_app_doom: the doomgeneric platform layer for bare_app (GPLv2, like
 * doomgeneric it is linked with). Started by bare_app's src/games/doom.c
 * with the socket and the frame memory of game_ipc.h; draws frames scaled
 * to the video layer (4:3, centred) and turns gamepad buttons into Doom
 * keys, laid out as the SDK's other shooters (DOOM 3's): R1 fire, A use,
 * L2/R2 the previous/next weapon, the D-pad walks and strafes. The left
 * stick walks and strafes (Doom's digital joystick, running when pushed
 * far), the right one turns at a rate (a mouse's moves, up to 240 degrees
 * a second, the push squared); with DOOM_ONE_STICK (the GO Advance) the
 * one stick turns and walks. In the menus the stick moves as the D-pad.
 * A USB mouse turns (sideways moves only: up and down would walk), its
 * buttons are Doom's (fire, strafe, forward), the wheel picks the next
 * weapon.
 * Arguments are Doom's own
 * (bare_app passes -iwad). Config and saved games go to the
 * current directory.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "d_event.h"
#include "d_loop.h"
#include "doomgeneric.h"
#include "doomkeys.h"
#include "doomstat.h"
#include "i_system.h"
#include "i_timer.h"
#include "m_controls.h"
#include "p_saveg.h"

#include "core/input.h"
#include "games/game_ipc_client.h"

#define SRC_W DOOMGENERIC_RESX
#define SRC_H DOOMGENERIC_RESY
#define QUEUE 64
#define WEAPON_HOLD_MS 100	/* a digit key must be down for a whole tic */
#define STICK_WALK 0.3f		/* a stick's push that walks */
#define STICK_RUN 0.8f		/* and runs */
#define TURN_MAX 1248.0f	/* angleturn a tic at full push: 240 degrees a second */

/* m_menu.c */
extern int messageToPrint;
extern boolean messageNeedsInput;
extern int saveStringEnter, saveSlot, saveCharIndex;
extern char savegamestrings[10][SAVESTRINGSIZE];

static struct game_link app;	/* bare_app */
static int dst_x, dst_y, dst_w, dst_h;
static int *xmap, *ymap;
static volatile sig_atomic_t stop;
static uint32_t last[SRC_W * SRC_H];	/* the frame published last */
static bool have_last;
static int last_tic = -1;	/* gametic of the frame shown or told unchanged */

static struct {
	unsigned char pressed, key;
} queue[QUEUE];
static unsigned q_head, q_tail;
static unsigned char down_key[GP_COUNT];	/* key sent for a held button, 0 none */
static unsigned char weapon_key;
static uint32_t weapon_release;
static int mouse_buttons;	/* a USB mouse's, bit per GAME_MOUSE_* */
static float axis[GP_AXIS_COUNT];	/* the sticks, -1..1 */
static bool one_stick;		/* DOOM_ONE_STICK: it turns and walks */
static int joy_sent[3];		/* the joystick event posted last: run bit, y, strafe */
static float turn_left;		/* mouse counts of the stick's turn not yet posted */
static struct timespec turn_time;	/* when the stick's turn was counted last */
static int mouse_dx;		/* its moves not yet posted */
static bool mouse_changed;

static void push(int pressed, unsigned char key)
{
	if (q_head - q_tail == QUEUE)
		return;
	queue[q_head % QUEUE].pressed = pressed;
	queue[q_head % QUEUE].key = key;
	q_head++;
}

/* ---- buttons -> keys ---------------------------------------------------- */

static bool in_menu(void)
{
	return menuactive || messageToPrint;
}

/*
 * Weapon slots behind the digit keys 1..7. The next slot after the current
 * weapon's one (dir 1, or before it: -1) that holds an owned weapon; 0 if
 * there is none.
 */
static unsigned char next_weapon_key(int dir)
{
	static const unsigned char slot_of[NUMWEAPONS] = {
		[wp_fist] = 1, [wp_chainsaw] = 1, [wp_pistol] = 2, [wp_shotgun] = 3,
		[wp_supershotgun] = 3, [wp_chaingun] = 4, [wp_missile] = 5, [wp_plasma] = 6,
		[wp_bfg] = 7,
	};
	const player_t *p = &players[consoleplayer];
	weapontype_t cur = p->pendingweapon != wp_nochange ? p->pendingweapon : p->readyweapon;
	int slot = slot_of[cur], i, w;

	for (i = 1; i <= 7; i++) {
		int s = ((slot - 1 + dir * i) % 7 + 7) % 7 + 1;

		for (w = 0; w < NUMWEAPONS; w++)
			if (p->weaponowned[w] && (int)slot_of[w] == s && w != (int)cur)
				return '0' + s;
	}
	return 0;
}

/*
 * One key per button, chosen when it is pressed: A is Enter in the menu,
 * "y" in a yes/no question, use in the game.
 */
static unsigned char key_for(enum gp_button b)
{
	switch (b) {
	case GP_UP:     return KEY_UPARROW;	/* forward in the game */
	case GP_DOWN:   return KEY_DOWNARROW;
	case GP_LEFT:   return in_menu() ? KEY_LEFTARROW : KEY_STRAFE_L;
	case GP_RIGHT:  return in_menu() ? KEY_RIGHTARROW : KEY_STRAFE_R;
	case GP_A:
		if (messageToPrint && messageNeedsInput)
			return key_menu_confirm;
		return in_menu() ? KEY_ENTER : KEY_USE;
	case GP_B:      return in_menu() ? KEY_BACKSPACE : KEY_RSHIFT;	/* run */
	case GP_R1:     return in_menu() ? 0 : KEY_FIRE;
	case GP_Y:					/* automap */
	case GP_SELECT:
	case GP_F4:     return KEY_TAB;
	case GP_START:
	case GP_F1:     return KEY_ESCAPE;		/* menu */
	case GP_F2:     return KEY_F9;		/* quick load */
	case GP_F3:     return KEY_F6;		/* quick save */
	default:        return 0;
	}
}

/* The previous (dir -1) or next weapon: a short digit key press */
static void change_weapon(int dir)
{
	unsigned char key;

	if (!weapon_key && gamestate == GS_LEVEL && !in_menu() && (key = next_weapon_key(dir))) {
		push(1, key);
		weapon_key = key;
		weapon_release = DG_GetTicksMs() + WEAPON_HOLD_MS;
	}
}

/* stick: a direction the left stick made (the D-pad's in the menus only) */
static void on_button(enum gp_button b, bool pressed, bool stick)
{
	unsigned char key;

	if ((unsigned)b >= GP_COUNT)
		return;
	if (b == GP_L2 || b == GP_R2) {
		if (pressed)
			change_weapon(b == GP_L2 ? -1 : 1);
		return;
	}
	if (stick && pressed && !in_menu())
		return;		/* the stick walks by its axes */
	if (pressed) {
		key = key_for(b);
		if (!key || down_key[b])
			return;
		down_key[b] = key;
		push(1, key);
	} else if (down_key[b]) {
		push(0, down_key[b]);	/* the key it pressed, even if the state changed */
		down_key[b] = 0;
	}
}

/* -1, 0 or 1: where a stick's axis is pushed past STICK_WALK */
static int stick_dir(float v)
{
	return v > STICK_WALK ? 1 : v < -STICK_WALK ? -1 : 0;
}

/*
 * The sticks, after the messages: walking and strafing as Doom's joystick
 * (posted when it changes), turning as a mouse's moves for the time since
 * the last count (Doom takes those once a tic: the turn of a frame of
 * several tics comes in its first one)
 */
static void sticks(void)
{
	const bool play = gamestate == GS_LEVEL && !in_menu();
	const float fwd = play ? -axis[GP_AXIS_LY] : 0;
	const float side = play && !one_stick ? axis[GP_AXIS_LX] : 0;
	const float turn = play ? axis[one_stick ? GP_AXIS_LX : GP_AXIS_RX] : 0;
	const float push = fabsf(fwd) > fabsf(side) ? fabsf(fwd) : fabsf(side);
	int joy[3] = {
		push > STICK_RUN && joybspeed >= 0 && joybspeed < 20 ? 1 << joybspeed : 0,
		-stick_dir(fwd),	/* Doom's joystick: forward is up, negative */
		stick_dir(side),
	};
	struct timespec now;
	float dt;

	if (memcmp(joy, joy_sent, sizeof(joy))) {
		event_t ev = { .type = ev_joystick, .data1 = joy[0], .data2 = 0,
			       .data3 = joy[1], .data4 = joy[2] };

		D_PostEvent(&ev);
		memcpy(joy_sent, joy, sizeof(joy));
	}
	clock_gettime(CLOCK_MONOTONIC, &now);
	dt = (float)(now.tv_sec - turn_time.tv_sec) + (float)(now.tv_nsec - turn_time.tv_nsec) / 1e9f;
	turn_time = now;
	if (dt > 0.1f)
		dt = 0.1f;	/* a pause does not turn by its length */
	if (turn == 0) {
		turn_left = 0;
		return;
	}
	/* angleturn = counts * (mouseSensitivity + 5) / 10 * 8 (G_BuildTiccmd) */
	turn_left += turn * fabsf(turn) * TURN_MAX * TICRATE * dt * 10.0f / 8.0f /
		     (float)(mouseSensitivity + 5);
	if ((int)turn_left) {
		mouse_dx += (int)turn_left;
		turn_left -= (int)turn_left;
		mouse_changed = true;
	}
}

/*
 * The save menu asks for a name, typed, and saves only with one: a gamepad
 * has no letters. An empty slot chosen gets one at once, the level and the
 * time ("E1M1 05:17"), so A (Enter) saves it; B (Backspace) still takes it
 * back letter by letter for a USB keyboard's own. A slot that has a name
 * keeps it. Once for each slot chosen: an emptied name stays empty.
 */
static void name_save(void)
{
	static bool named;
	char *name;
	time_t now;
	struct tm tm;

	if (!saveStringEnter) {
		named = false;
		return;
	}
	if (named)
		return;
	named = true;
	name = savegamestrings[saveSlot];
	if (name[0])
		return;
	now = time(NULL);
	localtime_r(&now, &tm);
	if (gamemode == commercial)
		snprintf(name, SAVESTRINGSIZE, "MAP%02d %02d:%02d", gamemap, tm.tm_hour, tm.tm_min);
	else
		snprintf(name, SAVESTRINGSIZE, "E%dM%d %02d:%02d", gameepisode, gamemap,
			 tm.tm_hour, tm.tm_min);
	saveCharIndex = strlen(name);
}

static void pump(void)
{
	struct game_msg m;
	int n;

	if (stop)
		I_Quit();	/* SIGTERM from bare_app: leave saving the config */
	while ((n = game_link_recv(&m)) > 0) {
		if (m.type == GAME_MSG_BUTTON) {
			on_button(m.code, m.pressed, m.flags & GAME_BTN_STICK);
		} else if (m.type == GAME_MSG_AXIS && m.code < GP_AXIS_COUNT) {
			axis[m.code] = (float)m.value / GAME_AXIS_MAX;
		} else if (m.type == GAME_MSG_MOUSE_BUTTON && m.code <= GAME_MOUSE_MIDDLE) {
			if (m.pressed)
				mouse_buttons |= 1 << m.code;
			else
				mouse_buttons &= ~(1 << m.code);
			mouse_changed = true;
		} else if (m.type == GAME_MSG_MOUSE_MOVE && m.code == GAME_MOUSE_X) {
			mouse_dx += m.value;
			mouse_changed = true;
		} else if (m.type == GAME_MSG_MOUSE_MOVE && m.code == GAME_MOUSE_WHEEL && m.value) {
			change_weapon(1);
		}
	}
	if (n < 0)
		I_Quit();	/* bare_app is gone */
	sticks();
	name_save();
	if (mouse_changed) {
		/* Doom's mouse buttons are its bits 0..2: fire, strafe, forward */
		event_t ev = { .type = ev_mouse, .data1 = mouse_buttons, .data2 = mouse_dx };

		D_PostEvent(&ev);
		mouse_dx = 0;
		mouse_changed = false;
	}
	if (weapon_key && (int32_t)(DG_GetTicksMs() - weapon_release) >= 0) {
		push(0, weapon_key);
		weapon_key = 0;
	}
}

/* ---- doomgeneric platform ----------------------------------------------- */

void DG_Init(void)
{
	int x, y;

	/* 4:3 like on a CRT, as large as the layer allows */
	dst_h = app.shm->height;
	dst_w = dst_h * 4 / 3;
	if (dst_w > (int)app.shm->width) {
		dst_w = app.shm->width;
		dst_h = dst_w * 3 / 4;
	}
	dst_x = (app.shm->width - dst_w) / 2;
	dst_y = (app.shm->height - dst_h) / 2;
	xmap = malloc(sizeof(*xmap) * dst_w);
	ymap = malloc(sizeof(*ymap) * dst_h);
	if (!xmap || !ymap)
		I_Error("out of memory");
	for (x = 0; x < dst_w; x++)
		xmap[x] = x * SRC_W / dst_w;
	for (y = 0; y < dst_h; y++)
		ymap[y] = y * SRC_H / dst_h;
}

void DG_DrawFrame(void)
{
	uint8_t *frame = game_link_frame(&app);
	int x, y;

	/*
	 * TryRunTics() returns at a tic boundary even when no tic ran, so about
	 * every second frame repeats the previous one: not worth a copy and a
	 * page flip in the app. A tic that left the picture as it was (a menu,
	 * the player standing) is still a frame of the game: the app is told,
	 * so its frame rate stays 35 over a still picture.
	 */
	if (have_last && !memcmp(last, DG_ScreenBuffer, sizeof(last))) {
		if (gametic != last_tic) {
			last_tic = gametic;
			if (game_link_same(&app) < 0)
				I_Quit();	/* bare_app is gone */
		}
		pump();
		return;
	}
	last_tic = gametic;
	memcpy(last, DG_ScreenBuffer, sizeof(last));
	have_last = true;
	for (y = 0; y < dst_h; y++) {
		uint32_t *out = (uint32_t *)(frame + (size_t)(dst_y + y) * app.shm->stride) + dst_x;
		const uint32_t *in = DG_ScreenBuffer + ymap[y] * SRC_W;

		if (y && ymap[y] == ymap[y - 1]) {
			memcpy(out, (uint8_t *)out - app.shm->stride, (size_t)dst_w * 4);
			continue;
		}
		for (x = 0; x < dst_w; x++)
			out[x] = in[xmap[x]] & 0xffffff;
	}
	if (game_link_publish(&app) < 0)
		I_Quit();	/* bare_app is gone */
	pump();
}

void DG_SleepMs(uint32_t ms)
{
	struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };

	nanosleep(&ts, NULL);
}

/*
 * bare_app stops the game while it is minimised (SIGSTOP). The game's clock
 * leaves such gaps out: Doom would otherwise run the missed tics at once.
 */
#define TICKS_GAP_MS 500

uint32_t DG_GetTicksMs(void)
{
	static uint32_t last, skipped;
	struct timespec ts;
	uint32_t now;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	now = (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
	if (last && now - last > TICKS_GAP_MS)
		skipped += now - last;
	last = now;
	return now - skipped;
}

int DG_GetKey(int *pressed, unsigned char *key)
{
	pump();
	if (q_tail == q_head)
		return 0;
	*pressed = queue[q_tail % QUEUE].pressed;
	*key = queue[q_tail % QUEUE].key;
	q_tail++;
	return 1;
}

void DG_SetWindowTitle(const char *title)
{
	(void)title;
}

static void on_term(int sig)
{
	(void)sig;
	stop = 1;
}

int main(int argc, char **argv)
{
	struct sigaction sa = { .sa_handler = on_term };

	setvbuf(stdout, NULL, _IOLBF, 0);
	if (game_link_open(&app, false) < 0) {
		fprintf(stderr, "bare_app_doom: started by bare_app only (%s)\n", strerror(errno));
		return 2;
	}
	sigaction(SIGTERM, &sa, NULL);
	one_stick = getenv("DOOM_ONE_STICK") != NULL;
	sigaction(SIGINT, &sa, NULL);
	doomgeneric_Create(argc, argv);
	for (;;)
		doomgeneric_Tick();
	return 0;
}
