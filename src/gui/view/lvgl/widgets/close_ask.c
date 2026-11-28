/*
 * The one question about closing the running game (invariant 13; the
 * review of B-1): "Close the game «…»?", Cancel focused, from X on a
 * minimised game's tile (home, the library), the quick menu's "Close the
 * game" over a game, Y in the task manager, and "close it and start the
 * other one?" when another game is picked.
 *
 * A question is about the run of the game it was asked for
 * (view_game_run_id()), not about whatever runs when it is answered:
 * Close closes only that run, and the question goes as soon as that run
 * ends in any way (ui_close_game_ended(), NOTIFY_GAME_ENDED: closed
 * elsewhere, quit, crashed) as if Cancel had been chosen. One question at
 * a time.
 *
 * The quick menu's asks over the screen shown after the game is minimised
 * (ui_close_game_later(); screens.c calls ui_close_game_screen() for every
 * screen shown, and home once its tiles are made): home for a game of its
 * tiles, the screen it was started from for a program without a tile (the
 * stress test, started in the settings). A question waiting is about its
 * run too: if that run is gone (or is no longer minimised) by then it is
 * dropped. Cancel there goes back to the game. A question up when its
 * screen is built again (home's games changed under it) goes with it and
 * is asked again over the new one, as it was.
 */
#include <stdio.h>

#include "../widget.h"
#include "core/log.h"
#ifdef CONFIG_GAMES
#include "games/game.h"
#endif

static struct {
	struct dialog *dialog;	/* the question up, NULL none */
	unsigned run;		/* the run it is about */
	bool from_game;		/* Cancel: back to the game */
	void (*done)(void *ud);
	void *ud;
	void (*start)(void *ud);	/* ui_close_and_start(): what was picked */
	unsigned later;		/* ui_close_game_later(): the run, 0 none */
	bool later_from_game;
} q;

static const char *title(void)
{
#ifdef CONFIG_GAMES
	struct game_ref g = view_game();

	if (g.def)
		return game_title(g);
#endif
	return "";
}

static void on_yes(void *ud)
{
	void (*done)(void *) = q.done, (*start)(void *) = q.start;
	bool same = view_game_run_id() == q.run;

	q.done = NULL;
	q.start = NULL;
	if (same)
		view_game_close();	/* that run only: the one asked about */
	else
		LOGI("close", "the game asked about has ended: nothing to close");
	if (start)
		start(ud);
	if (done)
		done(ud);
}

static void on_no(void *ud)
{
	void (*done)(void *) = q.done;

	q.done = NULL;
	q.start = NULL;
	if (q.from_game && view_game_run_id() == q.run)
		view_game_unminimize();	/* from the game's quick menu: back to it */
	if (done)
		done(ud);
}

static bool ask(lv_obj_t *scr, const char *text, const char *ok, bool from_game, void (*done)(void *),
		void (*start)(void *), void *ud)
{
	if (q.dialog || !view_game_run_id())
		return false;
	q.run = view_game_run_id();
	q.from_game = from_game;
	q.done = done;
	q.start = start;
	q.ud = ud;
	LOGD("close", "asked about run %u", q.run);
	ui_confirm_owned(scr, text, ok, on_yes, on_no, ud, &q.dialog);
	return q.dialog != NULL;
}

void ui_close_game(lv_obj_t *scr, bool from_game, void (*done)(void *ud), void *ud)
{
	char text[256];

	snprintf(text, sizeof(text), tr(S_GAME_CLOSE_ASK_FMT), title());
	if (!ask(scr, text, tr(S_CLOSE), from_game, done, NULL, ud) && done)
		done(ud);	/* nothing asked: nothing waits for it */
}

void ui_close_and_start(lv_obj_t *scr, const char *picked, void (*start)(void *ud), void *ud)
{
	char text[256];

	snprintf(text, sizeof(text), tr(S_GAME_MINIMIZED_FMT), title(), picked);
	ask(scr, text, tr(S_CLOSE_AND_START), false, NULL, start, ud);
}

void ui_close_and_start_text(lv_obj_t *scr, const char *text, void (*start)(void *ud), void *ud)
{
	ask(scr, text, tr(S_CLOSE_AND_START), false, NULL, start, ud);
}

void ui_close_game_later(void)
{
	q.later = view_game_run_id();
	q.later_from_game = true;
	LOGD("close", "to ask about run %u", q.later);
}

static void ask_later(void *scr)
{
	if (!q.later)
		return;
	if (q.later != view_game_run_id() || view_video_minimized() == VIDEO_NONE) {
		LOGD("close", "run %u asked about is gone: not asked", q.later);
		q.later = 0;
		return;
	}
	if (lv_screen_active() != scr)
		return;		/* another screen came first: it asks */
	q.later = 0;
	ui_close_game(scr, q.later_from_game, NULL, NULL);
}

void ui_close_game_screen(lv_obj_t *scr)
{
	if (q.dialog && view_game_run_id() == q.run && !q.start && !q.done) {
		/* the screen under the question is built again: it goes with the
		 * old one, unanswered; asked again over the new one (a question
		 * with a screen's own done() goes with that screen) */
		q.later = q.run;
		q.later_from_game = q.from_game;
	}
	if (q.later)
		lv_async_call(ask_later, scr);	/* after the screen has its keys */
}

void ui_close_game_ended(void)
{
	q.later = 0;
	if (q.dialog && view_game_run_id() != q.run)
		ui_dialog_cancel(q.dialog);	/* about a run that is gone */
}
