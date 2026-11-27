/*
 * The file manager (SCREEN_FILES): two panels side by side as in Midnight
 * Commander, each a directory; the one the cursor is in is lit.
 *
 *   Up/Down   the cursor (L1/R1 a page)     Left/Right  the other panel
 *   A         into a directory, a file into the editor
 *   B         the directory above (at / the screen closes)
 *   X         the menu: edit, copy or move to the other panel, rename,
 *             delete, size, new folder or file, mark all...
 *   Y         marks the entry (copy, move, delete take the marked ones)
 *
 * Reading (directories, a text) is done here, it is quick; what changes a
 * file system is a job for control (ACT_FILES, services/files.h), which
 * runs it in a thread of its own: its progress comes in CTX_FILES and a
 * box shows it, B cancels it. Counting the size of directories is such a
 * job too (it may take long, it writes nothing): its sums come in a box,
 * a directory counted alone shows its size in its row from then on. The games card is mounted read-only: a job
 * that writes there asks first (once while the screen is open) and the
 * card is writable only while it runs (files_job_on_card()); a file of the
 * card is edited as any other. Names are typed on the on-screen keyboard
 * (the D-pad walks its keys, A types, X erases) or on a USB keyboard.
 *
 * The editor takes a text file of up to EDIT_MAX bytes in UTF-8, or in
 * Windows-1251 (files_text_encoding(): the Russian games' files; the title
 * says "CP1251", it is saved in it again, a character it has no byte for
 * is refused); another one it does not open, saying why (B11: no letter
 * lost without a word). The D-pad moves the
 * cursor, A a new line, X erases, Y shows the keyboard, F1 saves, B closes
 * (asking to save the changes); a USB keyboard types as on a computer
 * (Ctrl+S saves, Esc closes). The panels draw only the rows on the screen,
 * however long the directory is, and read their directory again when it
 * changes under them (looked at every WATCH_MS).
 */
#include <errno.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../widget.h"
#include "core/log.h"
#include "gui/action.h"
#include "services/files.h"
#ifdef CONFIG_SCREEN_MEDIA
#include "games/game.h"
#include "games/media_status.h"
#endif

#define EDIT_MAX (128 * 1024)	/* bytes of text the editor takes */
#define MAX_ROWS 40
#define WATCH_MS 2000		/* the panels' directories looked at */
#define MENU_MAX 14
#define COLOR_MARK lv_color_hex(0xffd23f)
#define COLOR_ROW_INK lv_color_hex(0x101216)	/* the text on the lit cursor row */

enum mode {
	M_PANELS,
	M_MENU,		/* X: what to do */
	M_CONFIRM,	/* delete? replace? */
	M_NAME,		/* a name typed */
	M_BUSY,		/* a job runs */
	M_EDITOR,
	M_EDITOR_ASK,	/* close: save the changes? */
	M_INFO,		/* a box to read (the size counted): A or B closes it */
};

enum menu_item {
	MI_VIEW, MI_EDIT, MI_COPY, MI_MOVE, MI_RENAME, MI_DELETE, MI_SIZE, MI_NEW_DIR, MI_NEW_FILE,
	MI_SAME_DIR,
	MI_MARK_ALL, MI_UNMARK, MI_EXIT,
};

struct panel {
	char dir[PATH_MAX];
	struct file_entry *e;
	int n;			/* entries; the rows are ".." (not at /) and them */
	int err;		/* the listing failed: errno */
	int cur, top;		/* the cursor's row, the first row shown */
	bool *marked;
	int nmarked;
	struct stat seen;	/* the directory when it was read */
	lv_obj_t *box, *path, *info;
	lv_obj_t *rows[MAX_ROWS], *icons[MAX_ROWS], *names[MAX_ROWS], *sizes[MAX_ROWS];
};

struct files {
	lv_obj_t *scr, *bar, *footer;
	struct panel p[2];
	lv_timer_t *watch;
	int active;
	int nrows;		/* rows a panel shows */
	int32_t row_h;
	enum mode mode;
	/* the menu */
	lv_obj_t *menu;
	lv_obj_t *menu_rows[MENU_MAX];
	enum menu_item menu_items[MENU_MAX];
	int menu_n, menu_cur;
	/* a question: what is done on yes */
	lv_obj_t *ask;
	struct files_job *pending;	/* posted on yes (delete, replace, the card) */
	enum mode ask_back;		/* where no goes */
	bool ask_card;			/* the question is: write onto the card? */
	bool ask_media;			/* ...close the minimised game for the viewer? */
	char media[PATH_MAX];		/* the file for the viewer */
	bool card_ok;			/* yes to that, while the screen is open */
	/* a name typed */
	lv_obj_t *name_box, *name_ta, *kb, *kb_hint;
	enum files_op name_op;		/* MKDIR, MKFILE, RENAME */
	bool shift;			/* a USB keyboard's Shift, Ctrl */
	bool ctrl;
	/* the job */
	lv_obj_t *busy, *busy_title, *busy_name, *busy_bar, *busy_count;
	bool waiting;		/* posted, its end not seen yet */
	unsigned job_seen;	/* ctx files.job seen last */
	char select_after[FILES_NAME_MAX];	/* the cursor to this name after it */
	/* the size counted: of what (a name, "3 items"), the directory whose
	 * rows show it ("" more than one, or a file) */
	char size_what[FILES_NAME_MAX + 16];
	char size_path[PATH_MAX];
	/* the job that ran last (its sources and where it wrote: the sizes
	 * counted there are stale after it); NULL none, or not kept */
	struct files_job *last;
	bool last_lost;		/* ...a job ran that could not be kept */
	/* the editor */
	lv_obj_t *ed, *ed_ta;
	char ed_path[PATH_MAX];
	bool ed_modified, ed_readonly, ed_kb, ed_close_after;
	bool ed_cp1251;		/* opened from Windows-1251: saved in it */
	bool ed_saving;
};

/* ---- small things -------------------------------------------------------- */

static int rows_of(const struct panel *p)
{
	return p->n + (strcmp(p->dir, "/") ? 1 : 0);
}

/* The entry of a row, NULL for ".." */
static const struct file_entry *entry_of(const struct panel *p, int row)
{
	int up = strcmp(p->dir, "/") ? 1 : 0;

	if (row < up || row - up >= p->n)
		return NULL;
	return &p->e[row - up];
}

static int index_of_row(const struct panel *p, int row)
{
	return row - (strcmp(p->dir, "/") ? 1 : 0);
}

static void human_size(char *buf, size_t size, uint64_t n)
{
	static const char units[] = "KMGT";
	double v = (double)n;
	int u = -1;

	if (n < 1024) {
		snprintf(buf, size, "%llu", (unsigned long long)n);
		return;
	}
	while (v >= 1024 && u < 3) {
		v /= 1024;
		u++;
	}
	snprintf(buf, size, v < 10 ? "%.1f%c" : "%.0f%c", v, units[u]);
}

static const char *err_text(int err)
{
	switch (err) {
	case EROFS:     return tr(S_FILES_ERR_ROFS);
	case ENOSPC:    return tr(S_FILES_ERR_NOSPC);
	case EEXIST:    return tr(S_FILES_ERR_EXIST);
	case EACCES:
	case EPERM:     return tr(S_FILES_ERR_ACCES);
	case ENOTEMPTY: return tr(S_FILES_ERR_NOTEMPTY);
	case EINVAL:    return tr(S_FILES_ERR_INVAL);
	case ENOENT:    return tr(S_FILES_ERR_NOENT);
	case EFBIG:     return tr(S_FILES_ERR_BIG);
	case EILSEQ:    return tr(S_FILES_ERR_BINARY);
	case EBUSY:     return tr(S_FILES_ERR_BUSY);
	default:        return strerror(err);
	}
}

static void toast_err(const char *name, int err)
{
	char msg[160];

	snprintf(msg, sizeof(msg), tr(S_FILES_FAILED_FMT), name, err_text(err));
	ui_toast(msg);
}

/* A label of the screen's look */
static lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, lv_color_t color)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, color, 0);
	lv_label_set_text(l, "");
	return l;
}

/* A label of one line: what does not fit ends in dots (without a height
 * of its own a label wraps instead and runs into the next row) */
static void one_line(lv_obj_t *l)
{
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_set_height(l, lv_font_get_line_height(lv_obj_get_style_text_font(l, 0)));
}

/* A box over the panels, in the middle */
static lv_obj_t *dialog_box(struct files *f, int32_t w)
{
	lv_obj_t *b = lv_obj_create(f->scr);

	lv_obj_remove_style_all(b);
	lv_obj_set_size(b, w, LV_SIZE_CONTENT);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(b, lv_color_hex(0x22262e), 0);
	lv_obj_set_style_border_width(b, 1, 0);
	lv_obj_set_style_border_color(b, UI_COLOR_ACCENT, 0);
	lv_obj_set_style_radius(b, ui_px(6), 0);
	lv_obj_set_style_pad_all(b, ui_px(10), 0);
	lv_obj_set_style_pad_row(b, ui_px(6), 0);
	lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scrollable(b, false);
	lv_obj_center(b);
	return b;
}

/* ---- the panels ------------------------------------------------------------- */

/* The path from its end, as much as fits in chars */
static void path_fit(char *buf, size_t size, const char *path, int chars)
{
	size_t n = strlen(path);

	if ((int)n <= chars || chars < 4) {
		snprintf(buf, size, "%s", path);
		return;
	}
	snprintf(buf, size, "\xe2\x80\xa6%s", path + n - (size_t)(chars - 1));
}

static void draw_info(struct files *f, struct panel *p)
{
	const struct file_entry *e = entry_of(p, p->cur);
	char buf[96 + PATH_MAX], sz[16], when[24], path[PATH_MAX], target[PATH_MAX] = "?";
	ssize_t n;

	if (p->err) {
		ui_set_text(p->info, err_text(p->err));
		return;
	}
	if (p->nmarked) {
		snprintf(buf, sizeof(buf), tr(S_FILES_MARKED_FMT), p->nmarked);
		ui_set_text(p->info, buf);
		return;
	}
	if (!e) {
		if (!p->n)
			ui_set_text(p->info, tr(S_FILES_EMPTY));
		else {
			snprintf(buf, sizeof(buf), tr(S_FILES_ITEMS_FMT), p->n);
			ui_set_text(p->info, buf);
		}
		return;
	}
	/* a link: where it leads (the fonts have no arrow) */
	if (e->link && files_join(path, sizeof(path), p->dir, e->name) &&
	    (n = readlink(path, target, sizeof(target) - 1)) >= 0)
		target[n] = '\0';
	strftime(when, sizeof(when), "%Y-%m-%d %H:%M", localtime(&e->mtime));
	if (e->dir && !e->sized)
		snprintf(sz, sizeof(sz), "%s", "DIR");
	else
		human_size(sz, sizeof(sz), e->dir ? e->tree_size : e->size);
	snprintf(buf, sizeof(buf), "%s    %s%s%s", sz, when, e->link ? "    -> " : "", e->link ? target : "");
	(void)f;
	ui_set_text(p->info, buf);
}

static void draw_panel(struct files *f, int which)
{
	struct panel *p = &f->p[which];
	bool active = which == f->active && f->mode != M_EDITOR && f->mode != M_EDITOR_ASK;
	int n = rows_of(p);
	int32_t w = lv_obj_get_content_width(p->box);
	int chars = (int)(w / LV_MAX(lv_font_get_line_height(UI_FONT_SMALL) / 2, 1));
	char buf[PATH_MAX + 8];

	path_fit(buf, sizeof(buf), p->dir, chars);
	ui_set_text(p->path, buf);
	lv_obj_set_style_border_color(p->box, active ? UI_COLOR_ACCENT : UI_COLOR_LINE, 0);
	lv_obj_set_style_text_color(p->path, active ? lv_color_white() : UI_COLOR_DIM, 0);
	/* the cursor in view */
	if (p->cur >= n)
		p->cur = n ? n - 1 : 0;
	if (p->cur < 0)
		p->cur = 0;
	if (p->cur < p->top)
		p->top = p->cur;
	if (p->cur >= p->top + f->nrows)
		p->top = p->cur - f->nrows + 1;
	if (p->top > LV_MAX(n - f->nrows, 0))
		p->top = LV_MAX(n - f->nrows, 0);
	for (int r = 0; r < f->nrows; r++) {
		int row = p->top + r;
		const struct file_entry *e = entry_of(p, row);
		bool here = row == p->cur, marked = e && p->marked[index_of_row(p, row)];
		lv_color_t ink = marked ? COLOR_MARK : lv_color_white();
		char name[FILES_NAME_MAX + 8], sz[16] = "";

		lv_obj_set_hidden(p->rows[r], row >= n);
		if (row >= n)
			continue;
		ui_set_text(p->icons[r], !e ? LV_SYMBOL_UP : e->dir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_FILE);
		snprintf(name, sizeof(name), "%s", e ? e->name : "..");
		if (e && (!e->dir || e->sized))
			human_size(sz, sizeof(sz), e->dir ? e->tree_size : e->size);
		/* the cursor's name runs when it does not fit, the others end in dots */
		if (lv_label_get_long_mode(p->names[r]) !=
		    (here ? LV_LABEL_LONG_MODE_SCROLL_CIRCULAR : LV_LABEL_LONG_MODE_DOTS))
			lv_label_set_long_mode(p->names[r], here ? LV_LABEL_LONG_MODE_SCROLL_CIRCULAR
								 : LV_LABEL_LONG_MODE_DOTS);
		ui_set_text(p->names[r], name);
		ui_set_text(p->sizes[r], sz);
		if (here && active) {
			lv_obj_set_style_bg_opa(p->rows[r], LV_OPA_COVER, 0);
			lv_obj_set_style_bg_color(p->rows[r], UI_COLOR_ACCENT, 0);
			ink = marked ? lv_color_hex(0x6a4a00) : COLOR_ROW_INK;
		} else if (here) {
			lv_obj_set_style_bg_opa(p->rows[r], LV_OPA_COVER, 0);
			lv_obj_set_style_bg_color(p->rows[r], UI_COLOR_LINE, 0);
		} else {
			lv_obj_set_style_bg_opa(p->rows[r], LV_OPA_TRANSP, 0);
		}
		lv_obj_set_style_text_color(p->names[r], ink, 0);
		lv_obj_set_style_text_color(p->icons[r], ink, 0);
		lv_obj_set_style_text_color(p->sizes[r], here && active ? COLOR_ROW_INK : UI_COLOR_DIM, 0);
	}
	/* the rows are the panel's own (a row per line it keeps): the bar
	 * says where they are in the directory */
	if (!lv_obj_is_hidden(p->rows[0])) {
		lv_area_t track;

		lv_obj_update_layout(p->box);
		lv_obj_get_coords(p->rows[0], &track);
		track.y2 = track.y1 + f->nrows * f->row_h - 1;
		ui_list_bar(p->box, &track, p->top, f->nrows, n);
	}
	draw_info(f, p);
}

static void draw(struct files *f)
{
	draw_panel(f, 0);
	draw_panel(f, 1);
}

/* The directory read again; the cursor on name if it is there, else where
 * it was. The sizes counted stay with the directories still there (the
 * entries before are this directory's: enter() drops another's first; a
 * job drops the ones it changed, stale_sizes()) */
static void load(struct panel *p, const char *name)
{
	struct file_entry *e = NULL;
	int n;

	if (stat(p->dir, &p->seen) < 0)
		memset(&p->seen, 0, sizeof(p->seen));
	n = files_list(p->dir, &e);
	for (int i = 0; i < p->n; i++)
		for (int k = 0; p->e[i].sized && k < n; k++)
			if (e[k].dir && !strcmp(e[k].name, p->e[i].name)) {
				e[k].sized = true;
				e[k].tree_size = p->e[i].tree_size;
				break;
			}

	free(p->e);
	free(p->marked);
	p->e = NULL;
	p->marked = NULL;
	p->n = 0;
	p->nmarked = 0;
	p->err = n < 0 ? -n : 0;
	if (n > 0) {
		p->e = e;
		p->n = n;
	} else {
		free(e);
	}
	p->marked = calloc((size_t)(p->n ? p->n : 1), sizeof(bool));
	if (name && *name)
		for (int r = 0; r < rows_of(p); r++) {
			const struct file_entry *x = entry_of(p, r);

			if (x && !strcmp(x->name, name)) {
				p->cur = r;
				break;
			}
		}
}

/* The directory changed under the panel (another panel's job, a game, the
 * PC over the network): read again, the cursor on the same name, the marks
 * kept on the names that are still there */
static bool changed(const struct panel *p)
{
	struct stat st;

	if (stat(p->dir, &st) < 0)
		return p->seen.st_ino != 0;
	return st.st_ino != p->seen.st_ino || st.st_dev != p->seen.st_dev ||
	       st.st_mtim.tv_sec != p->seen.st_mtim.tv_sec || st.st_mtim.tv_nsec != p->seen.st_mtim.tv_nsec;
}

static void reload(struct panel *p)
{
	const struct file_entry *e = entry_of(p, p->cur);
	char keep[FILES_NAME_MAX];
	char **marked = NULL;
	int nm = 0;

	snprintf(keep, sizeof(keep), "%s", e ? e->name : "");
	if (p->nmarked && (marked = calloc((size_t)p->nmarked, sizeof(*marked))))
		for (int i = 0; i < p->n; i++)
			if (p->marked[i])
				marked[nm++] = strdup(p->e[i].name);
	load(p, keep);
	for (int k = 0; k < nm; k++) {
		for (int i = 0; marked[k] && i < p->n; i++)
			if (!strcmp(p->e[i].name, marked[k])) {
				p->marked[i] = true;
				p->nmarked++;
			}
		free(marked[k]);
	}
	free(marked);
}

static void enter(struct panel *p, const char *dir, const char *select)
{
	char to[PATH_MAX];

	snprintf(to, sizeof(to), "%s", dir);	/* dir may be the other panel's */
	memcpy(p->dir, to, sizeof(p->dir));
	p->cur = p->top = 0;
	free(p->e);	/* another directory's: nothing of it carried */
	p->e = NULL;
	p->n = 0;
	load(p, select);
}

static void go_up(struct panel *p)
{
	char parent[PATH_MAX], came_from[FILES_NAME_MAX];

	snprintf(came_from, sizeof(came_from), "%s", files_base(p->dir));
	files_parent(parent, sizeof(parent), p->dir);
	enter(p, parent, came_from);
}

static void panel_create(struct files *f, int which, lv_area_t *a)
{
	struct panel *p = &f->p[which];
	int32_t w = lv_area_get_width(a), h = lv_area_get_height(a), line;

	p->box = lv_obj_create(f->scr);
	lv_obj_remove_style_all(p->box);
	lv_obj_set_pos(p->box, a->x1, a->y1);
	lv_obj_set_size(p->box, w, h);
	lv_obj_set_style_border_width(p->box, LV_MAX(ui_px(1), 1), 0);
	lv_obj_set_style_border_color(p->box, UI_COLOR_LINE, 0);
	lv_obj_set_style_radius(p->box, ui_px(4), 0);
	lv_obj_set_style_pad_all(p->box, ui_px(4), 0);
	lv_obj_set_style_pad_right(p->box, ui_px(9), 0);	/* the bar of its rows */
	lv_obj_set_scrollable(p->box, false);
	lv_obj_set_flex_flow(p->box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(p->box, 0, 0);

	p->path = text(p->box, UI_FONT_SMALL, UI_COLOR_DIM);
	lv_obj_set_width(p->path, LV_PCT(100));
	lv_label_set_long_mode(p->path, LV_LABEL_LONG_MODE_CLIP);
	line = lv_font_get_line_height(UI_FONT_SMALL);
	f->nrows = (int)((h - 2 * ui_px(4) - 2 * line - ui_px(6)) / f->row_h);
	f->nrows = LV_CLAMP(1, f->nrows, MAX_ROWS);
	for (int r = 0; r < f->nrows; r++) {
		lv_obj_t *row = lv_obj_create(p->box);

		lv_obj_remove_style_all(row);
		lv_obj_set_size(row, LV_PCT(100), f->row_h);
		lv_obj_set_style_radius(row, ui_px(3), 0);
		lv_obj_set_style_pad_hor(row, ui_px(3), 0);
		lv_obj_set_scrollable(row, false);
		lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
		lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
		/* the icon apart: a long name runs, the icon stays */
		p->icons[r] = text(row, UI_FONT_SMALL, lv_color_white());
		lv_obj_set_width(p->icons[r], ui_icon_slot_w(UI_FONT_SMALL));
		lv_obj_set_style_text_align(p->icons[r], LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_set_style_margin_right(p->icons[r], ui_px(6), 0);
		p->names[r] = text(row, UI_FONT_SMALL, lv_color_white());
		one_line(p->names[r]);
		lv_obj_set_flex_grow(p->names[r], 1);
		p->sizes[r] = text(row, UI_FONT_SMALL, UI_COLOR_DIM);
		lv_obj_set_style_pad_left(p->sizes[r], ui_px(4), 0);
		p->rows[r] = row;
	}
	/* the info line at the bottom */
	p->info = text(p->box, UI_FONT_SMALL, UI_COLOR_DIM);
	lv_obj_set_width(p->info, LV_PCT(100));
	one_line(p->info);
	lv_obj_set_ignore_layout(p->info, true);	/* at the bottom */
	lv_obj_align(p->info, LV_ALIGN_BOTTOM_LEFT, 0, 0);
}

/* ---- the footer ----------------------------------------------------------- */

static void hints(struct files *f)
{
	switch (f->mode) {
	case M_PANELS:
		footer_set(f->footer, LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, tr(S_FILES_PANEL), "Y", tr(S_FILES_MARK),
			   "X", tr(S_FILES_MENU), "B", tr(S_FILES_UP), "A", tr(S_OK), NULL);
		break;
	case M_MENU:
		footer_set(f->footer, "B", tr(S_BACK), "A", tr(S_OK), NULL);
		break;
	case M_CONFIRM:
		footer_set(f->footer, "B", tr(S_FILES_NO), "A", tr(S_FILES_YES), NULL);
		break;
	case M_NAME:
		footer_set(f->footer, "B", tr(S_CANCEL), "F1", tr(S_OK), NULL);
		break;
	case M_BUSY:
		footer_set(f->footer, "B", tr(S_CANCEL), NULL);
		break;
	case M_EDITOR:
		if (f->ed_readonly)
			footer_set(f->footer, "B", tr(S_EDITOR_CLOSE), NULL);
		else if (f->ed_kb)
			footer_set(f->footer, "X", tr(S_EDITOR_ERASE), "B", tr(S_EDITOR_HIDE), "F1",
				   tr(S_EDITOR_SAVE), "A", tr(S_EDITOR_TYPE), NULL);
		else
			footer_set(f->footer, "Y", tr(S_EDITOR_KEYBOARD), "X", tr(S_EDITOR_ERASE), "B",
				   tr(S_EDITOR_CLOSE), "F1", tr(S_EDITOR_SAVE), "A", tr(S_EDITOR_NEWLINE),
				   NULL);
		break;
	case M_EDITOR_ASK:
		footer_set(f->footer, "B", tr(S_BACK), "X", tr(S_EDITOR_DISCARD), "A", tr(S_EDITOR_SAVE),
			   NULL);
		break;
	case M_INFO:
		footer_set(f->footer, "A", tr(S_OK), NULL);
		break;
	}
}

static void set_mode(struct files *f, enum mode m)
{
	f->mode = m;
	for (int i = 0; i < 2; i++)
		lv_obj_set_hidden(f->p[i].box, f->ed != NULL);
	hints(f);
	draw(f);
}

/* ---- the on-screen keyboard (a name, the editor) -------------------------- */

/* The cursor of a text shown, steady. It is drawn only in the focused state
 * (the theme), which the screen sets itself (nothing here is focused by a
 * group); the theme blinks it in that state: steady there too, and the
 * blink's phase reset (a cursor set where it is starts it again) */
static void cursor_show(lv_obj_t *ta)
{
	lv_obj_set_style_anim_duration(ta, 0, LV_PART_CURSOR);
	lv_obj_set_style_anim_duration(ta, 0, LV_PART_CURSOR | LV_STATE_FOCUSED);
	lv_obj_add_state(ta, LV_STATE_FOCUSED);
	lv_textarea_set_cursor_pos(ta, lv_textarea_get_cursor_pos(ta));
}

static void on_kb_event(lv_event_t *e);

/* The keyboard for ta, or hidden from it (ta keeps its cursor: the keyboard
 * takes the focused state away from the text it leaves, and gives it to the
 * one it gets, cursor_show() then again for the steady cursor); its hint above it
 * for the editor (a name's box has the hint inside) */
static void kb_show(struct files *f, lv_obj_t *ta, bool show)
{
	if (show && !f->kb) {
		f->kb = lv_keyboard_create(f->scr);
		lv_obj_set_style_text_font(f->kb, UI_FONT_MID, 0);
		lv_obj_set_size(f->kb, LV_PCT(100), lv_display_get_vertical_resolution(NULL) * 45 / 100);
		lv_obj_align(f->kb, LV_ALIGN_BOTTOM_MID, 0, -footer_height());
		ui_focus_style(f->kb);
		lv_group_remove_obj(f->kb);	/* the screen drives it (on_input) */
		/* as if focused by keys: the chosen key is lit */
		lv_obj_add_state(f->kb, LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY);
		lv_obj_set_style_bg_color(f->kb, UI_COLOR_ACCENT, LV_PART_ITEMS | LV_STATE_FOCUSED);
		lv_obj_set_style_bg_color(f->kb, UI_COLOR_ACCENT, LV_PART_ITEMS | LV_STATE_FOCUS_KEY);
		lv_obj_set_style_bg_opa(f->kb, LV_OPA_COVER, LV_PART_ITEMS | LV_STATE_FOCUSED);
		lv_obj_set_style_bg_opa(f->kb, LV_OPA_COVER, LV_PART_ITEMS | LV_STATE_FOCUS_KEY);
		lv_obj_set_style_text_color(f->kb, COLOR_ROW_INK, LV_PART_ITEMS | LV_STATE_FOCUSED);
		lv_obj_set_style_text_color(f->kb, COLOR_ROW_INK, LV_PART_ITEMS | LV_STATE_FOCUS_KEY);
		lv_buttonmatrix_set_selected_button(f->kb, 1);	/* "q", not the mode key */
		/* its own OK and hide keys */
		lv_obj_add_event_cb(f->kb, on_kb_event, LV_EVENT_READY, f);
		lv_obj_add_event_cb(f->kb, on_kb_event, LV_EVENT_CANCEL, f);
		f->kb_hint = text(f->scr, UI_FONT_SMALL, UI_COLOR_DIM);
		lv_label_set_text(f->kb_hint, tr(S_FILES_KB_HINT));
		lv_obj_align_to(f->kb_hint, f->kb, LV_ALIGN_OUT_TOP_LEFT, ui_margin(), -ui_px(2));
	}
	if (f->kb) {
		lv_keyboard_set_textarea(f->kb, show ? ta : NULL);
		lv_obj_set_hidden(f->kb, !show);
		if (ta)
			cursor_show(ta);
		lv_obj_set_hidden(f->kb_hint, !show || f->mode == M_NAME || f->name_box);
		if (show) {
			lv_obj_move_foreground(f->kb);
			/* on "q" each time: not on the hide key it was left on */
			lv_buttonmatrix_set_selected_button(f->kb, 1);
		}
	}
}

/* A button on the keyboard: the D-pad walks its keys, A presses one (the
 * keyboard's own handler types it, switches the letters...) */
static void kb_button(struct files *f, enum gp_button b)
{
	uint32_t key = b == GP_UP ? LV_KEY_UP : b == GP_DOWN ? LV_KEY_DOWN : b == GP_LEFT ? LV_KEY_LEFT
		     : b == GP_RIGHT ? LV_KEY_RIGHT : 0;

	if (key) {
		lv_obj_send_event(f->kb, LV_EVENT_KEY, &key);
		return;
	}
	if (b == GP_A) {
		uint32_t sel = lv_buttonmatrix_get_selected_button(f->kb);

		if (sel != LV_BUTTONMATRIX_BUTTON_NONE)
			lv_obj_send_event(f->kb, LV_EVENT_VALUE_CHANGED, &sel);
	}
}

/* ---- jobs --------------------------------------------------------------- */

static void busy_show(struct files *f)
{
	if (f->busy)
		return;
	f->busy = dialog_box(f, lv_display_get_horizontal_resolution(NULL) * 3 / 5);
	f->busy_title = text(f->busy, UI_FONT_MID, lv_color_white());
	f->busy_name = text(f->busy, UI_FONT_SMALL, UI_COLOR_DIM);
	lv_obj_set_width(f->busy_name, LV_PCT(100));
	one_line(f->busy_name);
	f->busy_bar = lv_bar_create(f->busy);
	lv_obj_set_size(f->busy_bar, LV_PCT(100), ui_px(10));
	f->busy_count = text(f->busy, UI_FONT_SMALL, UI_COLOR_DIM);
}

static void busy_hide(struct files *f)
{
	if (f->busy)
		lv_obj_delete(f->busy);
	f->busy = NULL;
}

static void ask(struct files *f, const char *question, struct files_job *on_yes, enum mode back);

/* Posts the job (ours from now on) and waits for its end. One that writes
 * onto the read-only games card asks first, once while the screen is open */
static void post(struct files *f, struct files_job *j, const char *select_after)
{
	if (select_after != f->select_after)
		snprintf(f->select_after, sizeof(f->select_after), "%s", select_after ? select_after : "");
	if (files_job_on_card(j)) {
		if (!f->card_ok) {
			char keep[FILES_NAME_MAX];

			snprintf(keep, sizeof(keep), "%s", f->select_after);
			ask(f, tr(S_FILES_CARD_ASK), j, f->ed ? M_EDITOR : M_PANELS);
			snprintf(f->select_after, sizeof(f->select_after), "%s", keep);
			f->ask_card = true;
			return;
		}
		j->card_rw = true;
	}
	f->waiting = true;
	free(f->last);
	f->last = files_job_dup(j);
	f->last_lost = !f->last;
	gui_action_post_data(ACT_FILES, 0, j);
	set_mode(f, M_BUSY);
	busy_show(f);
	ui_set_text(f->busy_title, tr(S_FILES_WORKING));
}

static void draw_busy(struct files *f, const struct files_progress *p)
{
	static const enum str_id titles[] = {
		[FILES_COPY] = S_FILES_COPYING, [FILES_MOVE] = S_FILES_MOVING,
		[FILES_DELETE] = S_FILES_DELETING, [FILES_MKDIR] = S_FILES_WORKING,
		[FILES_MKFILE] = S_FILES_WORKING, [FILES_RENAME] = S_FILES_WORKING,
		[FILES_SAVE] = S_FILES_SAVING, [FILES_SIZE] = S_FILES_SIZING,
	};
	char buf[96], a[16], b[16];
	int pct;

	if (!f->busy)
		return;
	ui_set_text(f->busy_title, tr(titles[p->op]));
	ui_set_text(f->busy_name, p->current);
	/* counting: how far it got, the end is not known */
	lv_obj_set_hidden(f->busy_bar, p->op == FILES_SIZE);
	if (p->op == FILES_SIZE) {
		human_size(a, sizeof(a), p->bytes_done);
		snprintf(buf, sizeof(buf), tr(S_FILES_SIZE_COUNT_FMT), p->files_done, p->dirs);
		snprintf(buf + strlen(buf), sizeof(buf) - strlen(buf), "    %s", a);
		ui_set_text(f->busy_count, buf);
		return;
	}
	if (p->bytes_total)
		pct = (int)(p->bytes_done * 100 / p->bytes_total);
	else
		pct = p->files_total ? p->files_done * 100 / p->files_total : 0;
	lv_bar_set_value(f->busy_bar, LV_CLAMP(0, pct, 100), LV_ANIM_OFF);
	human_size(a, sizeof(a), p->bytes_done);
	human_size(b, sizeof(b), p->bytes_total);
	if (p->bytes_total)
		snprintf(buf, sizeof(buf), "%d / %d    %s / %s", p->files_done, p->files_total, a, b);
	else
		snprintf(buf, sizeof(buf), "%d / %d", p->files_done, p->files_total);
	ui_set_text(f->busy_count, buf);
}

static void editor_close(struct files *f);
static void size_done(struct files *f, const struct files_progress *p);

/* path with its directory's links resolved (the entry itself may be gone,
 * or be a link: kept as it is), else path */
static void resolved(char *out, size_t size, const char *path)
{
	char dir[PATH_MAX], real[PATH_MAX];

	files_parent(dir, sizeof(dir), path);
	if (!realpath(dir, real) || !files_join(out, size, real, files_base(path)))
		snprintf(out, size, "%s", path);
}

/* Written to or taken from by the job: a counted directory that is one of
 * them, inside one or holds one has changed */
static bool touches(const char *w, const char *dir_path, const char *dir_real)
{
	char wr[PATH_MAX];

	resolved(wr, sizeof(wr), w);
	return files_inside(w, dir_path) || files_inside(dir_path, w) ||
	       files_inside(wr, dir_real) || files_inside(dir_real, wr);
}

/* Whether the last job may have changed what is in the directory at path:
 * each place it wrote or took from (copied or moved: the target, of the
 * same name in its directory, replaced or not; moved, deleted, renamed:
 * the source; renamed, made: the new name; saved: the file) */
static bool job_touched(const struct files_job *j, const char *path)
{
	char real[PATH_MAX], w[PATH_MAX], dir[PATH_MAX];

	if (!realpath(path, real))	/* gone, or a link that leads nowhere */
		snprintf(real, sizeof(real), "%s", path);
	switch (j->op) {
	case FILES_COPY:
	case FILES_MOVE:
		for (int s = 0; s < j->n; s++) {
			if (!files_join(w, sizeof(w), j->dir, files_base(files_job_src(j, s))) ||
			    touches(w, path, real))
				return true;
			if (j->op == FILES_MOVE && touches(files_job_src(j, s), path, real))
				return true;
		}
		return false;
	case FILES_DELETE:
		for (int s = 0; s < j->n; s++)
			if (touches(files_job_src(j, s), path, real))
				return true;
		return false;
	case FILES_MKDIR:
	case FILES_MKFILE:
		return !files_join(w, sizeof(w), j->dir, j->name) || touches(w, path, real);
	case FILES_RENAME:
		if (j->n < 1)
			return false;
		files_parent(dir, sizeof(dir), files_job_src(j, 0));
		return touches(files_job_src(j, 0), path, real) ||
		       !files_join(w, sizeof(w), dir, j->name) || touches(w, path, real);
	case FILES_SAVE:
		return touches(j->dir, path, real);
	case FILES_SIZE:
		return false;
	}
	return true;
}

/* The sizes counted that the last job may have changed are not known any
 * more (job_touched()). A job not kept: none is known */
static void stale_sizes(struct files *f)
{
	for (int k = 0; k < 2; k++) {
		struct panel *p = &f->p[k];

		for (int i = 0; i < p->n; i++) {
			char path[PATH_MAX];

			if (p->e[i].sized &&
			    (f->last_lost || !f->last || !files_join(path, sizeof(path), p->dir, p->e[i].name) ||
			     job_touched(f->last, path)))
				p->e[i].sized = false;
		}
	}
}

/* The job is over: the panels again, what it says */
static void job_end(struct files *f, const struct files_progress *p)
{
	bool saving = f->ed_saving;

	f->waiting = false;
	f->ed_saving = false;
	busy_hide(f);
	if (p->op == FILES_SIZE) {	/* nothing changed: the panels stay */
		size_done(f, p);
		return;
	}
	stale_sizes(f);	/* whatever its end: it may have changed some */
	if (p->state == FILES_FAILED)
		toast_err(p->failed[0] ? p->failed : "?", p->err);
	else if (p->state == FILES_CANCELLED)
		ui_toast(tr(S_FILES_CANCELLED));
	if (saving) {
		if (p->state == FILES_DONE) {
			f->ed_modified = false;
			ui_toast(tr(S_FILES_SAVED));
			if (f->ed_close_after) {
				editor_close(f);
				return;
			}
		}
		f->ed_close_after = false;
		set_mode(f, M_EDITOR);
		return;
	}
	for (int i = 0; i < 2; i++) {
		const struct file_entry *e = entry_of(&f->p[i], f->p[i].cur);
		char keep[FILES_NAME_MAX];

		snprintf(keep, sizeof(keep), "%s",
			 i == f->active && f->select_after[0] ? f->select_after : e ? e->name : "");
		load(&f->p[i], keep);
	}
	set_mode(f, M_PANELS);
}

/* ---- the selection ---------------------------------------------------------- */

/* The marked entries, all of them, else the one under the cursor (not
 * ".."): how many; their indexes into out unless it is NULL */
static int targets(const struct panel *p, int *out)
{
	int n = 0;

	if (p->nmarked) {
		for (int i = 0; i < p->n; i++)
			if (p->marked[i]) {
				if (out)
					out[n] = i;
				n++;
			}
		return n;
	}
	if (entry_of(p, p->cur)) {
		if (out)
			out[n] = index_of_row(p, p->cur);
		n++;
	}
	return n;
}

/* A job of the targets, every one (NULL none, or out of memory: a toast) */
static struct files_job *job_of(struct files *f, enum files_op op)
{
	struct panel *p = &f->p[f->active];
	int n = targets(p, NULL), *idx = NULL, made = 0, err = ENOMEM;
	char **src = NULL;
	struct files_job *j = NULL;

	if (!n)
		return NULL;
	idx = malloc((size_t)n * sizeof(*idx));
	src = calloc((size_t)n, sizeof(*src));
	if (idx && src && targets(p, idx) == n)
		for (made = 0; made < n; made++) {
			char path[PATH_MAX];

			if (!files_join(path, sizeof(path), p->dir, p->e[idx[made]].name)) {
				err = ENAMETOOLONG;
				break;
			}
			if (!(src[made] = strdup(path)))
				break;
		}
	if (made == n)
		j = files_job_new(op, (const char *const *)src, n, NULL, 0);
	if (!j)	/* never fewer than marked */
		toast_err(idx && src && made < n ? p->e[idx[made]].name : tr(S_FILES), err);
	for (int i = 0; src && i < n; i++)
		free(src[i]);
	free(src);
	free(idx);
	return j;
}

/* ---- questions ---------------------------------------------------------- */

static void ask_hide(struct files *f)
{
	if (f->ask)
		lv_obj_delete(f->ask);
	f->ask = NULL;
}

static void ask(struct files *f, const char *question, struct files_job *on_yes, enum mode back)
{
	lv_obj_t *l;

	ask_hide(f);
	f->ask = dialog_box(f, lv_display_get_horizontal_resolution(NULL) * 3 / 5);
	l = text(f->ask, UI_FONT_MID, lv_color_white());
	lv_obj_set_width(l, LV_PCT(100));
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
	lv_label_set_text(l, question);
	free(f->pending);
	f->pending = on_yes;
	f->ask_back = back;
	f->ask_card = f->ask_media = false;
	f->select_after[0] = '\0';
	set_mode(f, M_CONFIRM);
}

static void ask_answer(struct files *f, bool yes)
{
	struct files_job *j = f->pending;

	f->pending = NULL;
	ask_hide(f);
#ifdef CONFIG_SCREEN_MEDIA
	if (yes && f->ask_media) {
		set_mode(f, f->ask_back);
		media_select(f->media);
		gui_action_post(ACT_OPEN_SCREEN, SCREEN_MEDIA);
		return;
	}
#endif
	if (yes && j) {
		if (f->ask_card)
			f->card_ok = true;
		post(f, j, f->select_after);
		return;
	}
	free(j);
	/* a text not saved after all stays in the editor */
	f->ed_saving = f->ed_close_after = false;
	set_mode(f, f->ask_back);
}

/* ---- the size of directories -------------------------------------------- */

/* n with its thousands apart: 1 234 567 */
static void grouped(char *buf, size_t size, uint64_t n)
{
	char digits[24];
	int len = snprintf(digits, sizeof(digits), "%llu", (unsigned long long)n);
	size_t o = 0;

	for (int i = 0; i < len && o + 2 < size; i++) {
		if (i && (len - i) % 3 == 0)
			buf[o++] = ' ';
		buf[o++] = digits[i];
	}
	buf[o] = '\0';
}

/* The marked entries, else the directory under the cursor: counted */
static void size_count(struct files *f)
{
	struct panel *p = &f->p[f->active];
	struct files_job *j = job_of(f, FILES_SIZE);

	if (!j)
		return;
	f->size_path[0] = '\0';
	if (j->n == 1) {
		int idx;

		snprintf(f->size_what, sizeof(f->size_what), "%s", files_base(files_job_src(j, 0)));
		if (targets(p, &idx) == 1 && p->e[idx].dir)
			snprintf(f->size_path, sizeof(f->size_path), "%s", files_job_src(j, 0));
	} else {
		snprintf(f->size_what, sizeof(f->size_what), tr(S_FILES_ITEMS_FMT), j->n);
	}
	post(f, j, NULL);
}

/* The sums in a box; a directory counted alone keeps its size in its row */
static void size_done(struct files *f, const struct files_progress *p)
{
	char line[160], a[16], b[32], dir[PATH_MAX];
	lv_obj_t *l;

	if (p->state != FILES_DONE) {
		if (p->state == FILES_FAILED)
			toast_err(p->failed[0] ? p->failed : "?", p->err);
		else
			ui_toast(tr(S_FILES_CANCELLED));
		set_mode(f, M_PANELS);
		return;
	}
	/* in the rows of both panels when they show its directory */
	files_parent(dir, sizeof(dir), f->size_path);
	for (int k = 0; f->size_path[0] && k < 2; k++) {
		struct panel *pn = &f->p[k];

		for (int i = 0; !strcmp(pn->dir, dir) && i < pn->n; i++)
			if (pn->e[i].dir && !strcmp(pn->e[i].name, files_base(f->size_path))) {
				pn->e[i].sized = true;
				pn->e[i].tree_size = p->bytes_done;
			}
	}
	ask_hide(f);
	f->ask = dialog_box(f, LV_MIN(lv_display_get_horizontal_resolution(NULL) - 2 * ui_margin(),
				      LV_MAX(lv_display_get_horizontal_resolution(NULL) * 3 / 5, ui_px(360))));
	l = text(f->ask, UI_FONT_MID, lv_color_white());
	lv_obj_set_width(l, LV_PCT(100));
	one_line(l);
	lv_label_set_text(l, f->size_what);
	human_size(a, sizeof(a), p->bytes_done);
	grouped(b, sizeof(b), p->bytes_done);
	snprintf(line, sizeof(line), tr(S_FILES_SIZE_BYTES_FMT), a, b);
	lv_label_set_text(text(f->ask, UI_FONT_SMALL, lv_color_white()), line);
	human_size(a, sizeof(a), p->disk_bytes);
	snprintf(line, sizeof(line), tr(S_FILES_SIZE_DISK_FMT), a);
	lv_label_set_text(text(f->ask, UI_FONT_SMALL, UI_COLOR_DIM), line);
	snprintf(line, sizeof(line), tr(S_FILES_SIZE_COUNT_FMT), p->files_done, p->dirs);
	lv_label_set_text(text(f->ask, UI_FONT_SMALL, UI_COLOR_DIM), line);
	if (p->unreadable) {
		l = text(f->ask, UI_FONT_SMALL, COLOR_MARK);
		lv_obj_set_width(l, LV_PCT(100));
		lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
		snprintf(line, sizeof(line), tr(S_FILES_SIZE_UNREADABLE_FMT), p->unreadable);
		lv_label_set_text(l, line);
	}
	set_mode(f, M_INFO);
}

/* ---- the menu ------------------------------------------------------------- */

static void menu_hide(struct files *f)
{
	if (f->menu)
		lv_obj_delete(f->menu);
	f->menu = NULL;
}

static void menu_draw(struct files *f)
{
	for (int i = 0; i < f->menu_n; i++) {
		bool here = i == f->menu_cur;

		lv_obj_set_style_bg_opa(f->menu_rows[i], here ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
		lv_obj_set_style_text_color(f->menu_rows[i], here ? COLOR_ROW_INK : lv_color_white(), 0);
		if (here)
			ui_list_show(f->menu, f->menu_rows[i]);	/* whole rows */
	}
}

static void menu_add(struct files *f, enum menu_item item, enum str_id s)
{
	lv_obj_t *l;

	if (f->menu_n == MENU_MAX)
		return;
	l = text(f->menu, UI_FONT_SMALL, lv_color_white());
	lv_obj_set_width(l, LV_PCT(100));
	lv_obj_set_style_bg_color(l, UI_COLOR_ACCENT, 0);
	lv_obj_set_style_radius(l, ui_px(3), 0);
	lv_obj_set_style_pad_hor(l, ui_px(6), 0);
	lv_obj_set_style_pad_ver(l, ui_px(1), 0);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_set_height(l, lv_font_get_line_height(UI_FONT_SMALL) + 2 * ui_px(1));
	lv_label_set_text(l, tr(s));
	f->menu_rows[f->menu_n] = l;
	f->menu_items[f->menu_n++] = item;
}

static void menu_show(struct files *f)
{
	struct panel *p = &f->p[f->active], *o = &f->p[!f->active];
	const struct file_entry *e = entry_of(p, p->cur);
	bool some = targets(p, NULL) > 0;

	menu_hide(f);
	/* wide enough for its longest item on a small screen too */
	f->menu = dialog_box(f, LV_MIN(lv_display_get_horizontal_resolution(NULL) - 2 * ui_margin(),
				       LV_MAX(lv_display_get_horizontal_resolution(NULL) / 2, ui_px(320))));
	lv_obj_set_style_pad_row(f->menu, ui_px(2), 0);
	lv_obj_set_style_pad_all(f->menu, ui_px(6), 0);
	{
		/* between the header and the footer; more items scroll */
		lv_area_t body;

		ui_body_area(&body);
		lv_obj_set_style_max_height(f->menu, lv_area_get_height(&body), 0);
		lv_obj_set_scrollable(f->menu, true);
		ui_list(f->menu);	/* whole rows, the bar in its right padding */
	}
	f->menu_n = 0;
	f->menu_cur = 0;
#ifdef CONFIG_SCREEN_MEDIA
	if (e && !e->dir && !p->nmarked && media_kind_of(e->name) != MEDIA_NONE)
		menu_add(f, MI_VIEW, S_FILES_VIEW);
#endif
	if (e && !e->dir && !p->nmarked)
		menu_add(f, MI_EDIT, S_FILES_EDIT);
	if (some && strcmp(p->dir, o->dir)) {
		menu_add(f, MI_COPY, S_FILES_COPY);
		menu_add(f, MI_MOVE, S_FILES_MOVE);
	}
	if (e && !p->nmarked)
		menu_add(f, MI_RENAME, S_FILES_RENAME);
	if (some)
		menu_add(f, MI_DELETE, S_FILES_DELETE);
	/* a file's size is in its row already, a directory's is counted */
	if (p->nmarked || (e && e->dir))
		menu_add(f, MI_SIZE, S_FILES_SIZE);
	menu_add(f, MI_NEW_DIR, S_FILES_NEW_DIR);
	menu_add(f, MI_NEW_FILE, S_FILES_NEW_FILE);
	menu_add(f, MI_SAME_DIR, S_FILES_SAME_DIR);
	if (p->n)
		menu_add(f, p->nmarked ? MI_UNMARK : MI_MARK_ALL, p->nmarked ? S_FILES_UNMARK : S_FILES_MARK_ALL);
	menu_add(f, MI_EXIT, S_FILES_EXIT);
	menu_draw(f);
	set_mode(f, M_MENU);
}

static void name_ask(struct files *f, enum files_op op, const char *start);
static void editor_open(struct files *f, const char *path);

/* A file opened: pictures, videos and sound in the viewer, the rest in the
 * editor. The viewer takes the video layer: a minimised game would end */
static void open_file(struct files *f, const char *path, bool edit)
{
#ifdef CONFIG_SCREEN_MEDIA
	if (!edit && media_kind_of(path) != MEDIA_NONE) {
		snprintf(f->media, sizeof(f->media), "%s", path);
		if (view_video_minimized() != VIDEO_NONE) {
			ask(f, tr(S_MEDIA_GAME_ASK), NULL, M_PANELS);
			f->ask_media = true;
			return;
		}
		media_select(path);
		gui_action_post(ACT_OPEN_SCREEN, SCREEN_MEDIA);
		return;
	}
#endif
	(void)edit;
	editor_open(f, path);
}

/* Copy or move: asks first when a name is there already */
static void copy_or_move(struct files *f, enum files_op op)
{
	struct panel *o = &f->p[!f->active];
	struct files_job *j = job_of(f, op);
	char there[PATH_MAX];
	struct stat st;

	if (!j)
		return;
	snprintf(j->dir, sizeof(j->dir), "%s", o->dir);
	for (int i = 0; i < j->n; i++)
		if (files_join(there, sizeof(there), o->dir, files_base(files_job_src(j, i))) && lstat(there, &st) == 0) {
			char q[FILES_NAME_MAX + 96];

			j->overwrite = true;
			snprintf(q, sizeof(q), tr(S_FILES_REPLACE_ASK_FMT), files_base(files_job_src(j, i)));
			ask(f, q, j, M_PANELS);
			return;
		}
	post(f, j, NULL);
}

static void menu_choose(struct files *f)
{
	struct panel *p = &f->p[f->active], *o = &f->p[!f->active];
	const struct file_entry *e = entry_of(p, p->cur);
	enum menu_item item = f->menu_items[f->menu_cur];
	char path[PATH_MAX], q[FILES_NAME_MAX + 64], what[FILES_NAME_MAX + 16];
	struct files_job *j;

	menu_hide(f);
	set_mode(f, M_PANELS);
	switch (item) {
	case MI_VIEW:
	case MI_EDIT:
		if (e && files_join(path, sizeof(path), p->dir, e->name))
			open_file(f, path, item == MI_EDIT);
		break;
	case MI_COPY:
		copy_or_move(f, FILES_COPY);
		break;
	case MI_MOVE:
		copy_or_move(f, FILES_MOVE);
		break;
	case MI_RENAME:
		if (e)
			name_ask(f, FILES_RENAME, e->name);
		break;
	case MI_DELETE:
		j = job_of(f, FILES_DELETE);
		if (!j)
			break;
		if (j->n == 1)
			snprintf(what, sizeof(what), "%s", files_base(files_job_src(j, 0)));
		else
			snprintf(what, sizeof(what), tr(S_FILES_ITEMS_FMT), j->n);
		snprintf(q, sizeof(q), tr(S_FILES_DELETE_ASK_FMT), what);
		ask(f, q, j, M_PANELS);
		break;
	case MI_SIZE:
		size_count(f);
		break;
	case MI_NEW_DIR:
		name_ask(f, FILES_MKDIR, "");
		break;
	case MI_NEW_FILE:
		name_ask(f, FILES_MKFILE, "");
		break;
	case MI_SAME_DIR:
		enter(o, p->dir, e ? e->name : NULL);
		draw(f);
		break;
	case MI_MARK_ALL:
	case MI_UNMARK:
		for (int i = 0; i < p->n; i++)
			p->marked[i] = item == MI_MARK_ALL;
		p->nmarked = item == MI_MARK_ALL ? p->n : 0;
		draw(f);
		break;
	case MI_EXIT:
		gui_action_post(ACT_BACK, 0);
		break;
	}
}

/* ---- a name typed --------------------------------------------------------- */

static void name_hide(struct files *f)
{
	statusbar_set_title(f->bar, LV_SYMBOL_DIRECTORY, tr(S_FILES));
	view_input_keys(f, f->ed != NULL);
	kb_show(f, NULL, false);
	if (f->name_box)
		lv_obj_delete(f->name_box);
	f->name_box = f->name_ta = NULL;
}

static void name_ask(struct files *f, enum files_op op, const char *start)
{
	lv_obj_t *l;

	f->name_op = op;
	/* what is done in the header: the box stays small above the keyboard */
	statusbar_set_title(f->bar, LV_SYMBOL_EDIT, tr(op == FILES_RENAME ? S_FILES_RENAME
						     : op == FILES_MKDIR ? S_FILES_NEW_DIR : S_FILES_NEW_FILE));
	f->name_box = dialog_box(f, lv_display_get_horizontal_resolution(NULL) - 2 * ui_margin());
	lv_obj_set_style_pad_all(f->name_box, ui_px(6), 0);
	lv_obj_set_style_pad_row(f->name_box, ui_px(3), 0);
	lv_obj_align(f->name_box, LV_ALIGN_TOP_MID, 0, ui_header_h() + ui_px(4));
	f->name_ta = lv_textarea_create(f->name_box);
	lv_group_remove_obj(f->name_ta);
	lv_textarea_set_one_line(f->name_ta, true);
	lv_textarea_set_max_length(f->name_ta, FILES_NAME_MAX - 1);
	lv_textarea_set_placeholder_text(f->name_ta, tr(S_FILES_NAME));
	lv_obj_set_style_text_font(f->name_ta, UI_FONT_MID, 0);
	lv_obj_set_width(f->name_ta, LV_PCT(100));
	lv_textarea_set_text(f->name_ta, start);
	cursor_show(f->name_ta);
	l = text(f->name_box, UI_FONT_SMALL, UI_COLOR_DIM);
	lv_label_set_text(l, tr(S_FILES_KB_HINT));
	kb_show(f, f->name_ta, true);
	view_input_keys(f, true);
	set_mode(f, M_NAME);
}

static void name_done(struct files *f)
{
	struct panel *p = &f->p[f->active];
	const struct file_entry *e = entry_of(p, p->cur);
	const char *name = lv_textarea_get_text(f->name_ta);
	struct files_job *j;
	char keep[FILES_NAME_MAX];

	if (!*name || strchr(name, '/') || !strcmp(name, ".") || !strcmp(name, "..")) {
		toast_err(*name ? name : "\"\"", EINVAL);
		return;
	}
	if (f->name_op == FILES_RENAME && e && !strcmp(name, e->name)) {
		name_hide(f);
		set_mode(f, M_PANELS);
		return;
	}
	{
		char old[PATH_MAX];
		const char *src[] = { old };
		bool rename = f->name_op == FILES_RENAME && e && files_join(old, sizeof(old), p->dir, e->name);

		j = files_job_new(f->name_op, src, rename ? 1 : 0, NULL, 0);
	}
	if (!j)
		return;
	snprintf(j->name, sizeof(j->name), "%s", name);
	snprintf(j->dir, sizeof(j->dir), "%s", p->dir);
	snprintf(keep, sizeof(keep), "%s", name);
	name_hide(f);
	post(f, j, keep);
}

/* ---- the editor ------------------------------------------------------------ */

static void editor_title(struct files *f)
{
	char t[FILES_NAME_MAX + 48];

	snprintf(t, sizeof(t), "%s%s%s%s%s%s", f->ed_modified ? "*" : "", files_base(f->ed_path),
		 f->ed_cp1251 ? "  (CP1251)" : "", f->ed_readonly ? "  (" : "",
		 f->ed_readonly ? tr(S_EDITOR_READ_ONLY) : "", f->ed_readonly ? ")" : "");
	statusbar_set_title(f->bar, LV_SYMBOL_EDIT, t);
}

static void on_ta_changed(lv_event_t *e)
{
	struct files *f = lv_event_get_user_data(e);

	if (!f->ed_modified) {
		f->ed_modified = true;
		editor_title(f);
	}
}

static void editor_layout(struct files *f)
{
	lv_area_t a;
	int32_t kb_h = f->ed_kb ? lv_display_get_vertical_resolution(NULL) * 45 / 100 + lv_font_get_line_height(UI_FONT_SMALL) : 0;

	ui_body_area(&a);
	lv_obj_set_pos(f->ed, a.x1, a.y1);
	lv_obj_set_size(f->ed, lv_area_get_width(&a), LV_MAX(lv_area_get_height(&a) - kb_h, ui_cell() * 2));
}

static void editor_open(struct files *f, const char *path)
{
	char *txt;
	size_t len;
	int err = files_read_text(path, EDIT_MAX, &txt, &len);
	enum files_text_enc enc;

	if (err < 0) {
		toast_err(files_base(path), -err);
		return;
	}
	enc = files_text_encoding(txt, len);
	if (enc == FILES_TEXT_OTHER) {
		/* not a text it can keep every letter of: not opened */
		char msg[FILES_NAME_MAX + 128];

		snprintf(msg, sizeof(msg), LV_SYMBOL_WARNING "  %s: %s", files_base(path), tr(S_EDITOR_NOT_UTF8));
		ui_toast(msg);
		LOGI("files", "%s: not UTF-8 nor CP1251, not opened", path);
		free(txt);
		return;
	}
	if (enc == FILES_TEXT_CP1251) {
		char *u = files_cp1251_to_utf8(txt, len, &len);

		free(txt);
		if (!u) {
			toast_err(files_base(path), ENOMEM);
			return;
		}
		txt = u;
	}
	f->ed_cp1251 = enc == FILES_TEXT_CP1251;
	LOGI("files", "editing %s (%s)", path, f->ed_cp1251 ? "CP1251" : "UTF-8");
	snprintf(f->ed_path, sizeof(f->ed_path), "%s", path);
	/* the games card is read-only until something is written there */
	f->ed_readonly = access(path, W_OK) < 0 && !(errno == EROFS && files_card_ro(path));
	f->ed_modified = f->ed_kb = f->ed_close_after = false;
	f->ed = lv_textarea_create(f->scr);
	f->ed_ta = f->ed;
	ui_list_text(f->ed_ta);	/* the bar while some of the text is out */
	lv_group_remove_obj(f->ed_ta);
	lv_obj_set_style_text_font(f->ed_ta, UI_FONT_SMALL, 0);
	lv_obj_set_style_bg_color(f->ed_ta, UI_COLOR_BG2, 0);
	lv_obj_set_style_text_color(f->ed_ta, lv_color_white(), 0);
	lv_obj_set_style_border_color(f->ed_ta, UI_COLOR_LINE, 0);
	lv_textarea_set_text(f->ed_ta, txt);
	free(txt);
	lv_textarea_set_cursor_pos(f->ed_ta, 0);
	cursor_show(f->ed_ta);
	lv_obj_add_event_cb(f->ed_ta, on_ta_changed, LV_EVENT_VALUE_CHANGED, f);
	editor_layout(f);
	editor_title(f);
	view_input_keys(f, true);
	set_mode(f, M_EDITOR);
}

static void editor_close(struct files *f)
{
	char dir[PATH_MAX];

	kb_show(f, NULL, false);
	if (f->ed)
		lv_obj_delete(f->ed);
	f->ed = f->ed_ta = NULL;
	view_input_keys(f, false);
	statusbar_set_title(f->bar, LV_SYMBOL_DIRECTORY, tr(S_FILES));
	/* the panels as they are now: the file may have changed */
	files_parent(dir, sizeof(dir), f->ed_path);
	for (int i = 0; i < 2; i++)
		if (!strcmp(f->p[i].dir, dir)) {
			const struct file_entry *e = entry_of(&f->p[i], f->p[i].cur);
			char keep[FILES_NAME_MAX];

			snprintf(keep, sizeof(keep), "%s", e ? e->name : "");
			load(&f->p[i], keep);
		}
	set_mode(f, M_PANELS);
}

static void editor_save(struct files *f, bool close_after)
{
	const char *t = lv_textarea_get_text(f->ed_ta);
	struct files_job *j;

	if (f->ed_readonly) {
		toast_err(files_base(f->ed_path), EROFS);
		return;
	}
	if (f->ed_cp1251) {
		/* in the encoding it came in; a letter it has no byte for: not saved */
		size_t n;
		char *b = files_utf8_to_cp1251(t, strlen(t), &n);

		if (!b) {
			char msg[160];

			snprintf(msg, sizeof(msg), LV_SYMBOL_WARNING "  %s", tr(S_EDITOR_NOT_CP1251));
			ui_toast(msg);
			return;
		}
		j = files_job_new(FILES_SAVE, NULL, 0, b, n);
		free(b);
	} else {
		j = files_job_new(FILES_SAVE, NULL, 0, t, strlen(t));
	}
	if (!j)
		return;
	snprintf(j->dir, sizeof(j->dir), "%s", f->ed_path);
	f->ed_saving = true;
	f->ed_close_after = close_after;
	post(f, j, NULL);
}

/* Closing with changes: save them? (A save, X discard, B back) */
static void editor_ask(struct files *f)
{
	lv_obj_t *l;

	ask_hide(f);
	f->ask = dialog_box(f, lv_display_get_horizontal_resolution(NULL) * 3 / 5);
	l = text(f->ask, UI_FONT_MID, lv_color_white());
	lv_label_set_text(l, tr(S_EDITOR_SAVE_ASK));
	set_mode(f, M_EDITOR_ASK);
}

static void editor_kb(struct files *f, bool on)
{
	f->ed_kb = on;
	kb_show(f, f->ed_ta, on);
	editor_layout(f);
	hints(f);
}

/* The cursor to the start or the end of its line (characters, UTF-8) */
static void editor_line_edge(struct files *f, bool end)
{
	const char *t = lv_textarea_get_text(f->ed_ta);
	uint32_t pos = lv_textarea_get_cursor_pos(f->ed_ta), ch = 0;
	const char *p = t, *line = t;
	uint32_t line_ch = 0;

	/* to the cursor, remembering where its line began */
	while (*p && ch < pos) {
		if (*p == '\n') {
			line = p + 1;
			line_ch = ch + 1;
		}
		p++;
		if ((*p & 0xc0) != 0x80)
			ch++;
	}
	if (!end) {
		lv_textarea_set_cursor_pos(f->ed_ta, (int32_t)line_ch);
		return;
	}
	(void)line;
	while (*p && *p != '\n') {
		p++;
		if ((*p & 0xc0) != 0x80)
			ch++;
	}
	lv_textarea_set_cursor_pos(f->ed_ta, (int32_t)ch);
}

static void editor_page(struct files *f, bool down)
{
	int lines = (int)(lv_obj_get_content_height(f->ed_ta) / lv_font_get_line_height(UI_FONT_SMALL));

	for (int i = 0; i < LV_MAX(lines - 1, 1); i++)
		(down ? lv_textarea_cursor_down : lv_textarea_cursor_up)(f->ed_ta);
}

/* ---- a USB keyboard ---------------------------------------------------------- */

/* US layout: the character of a key, shifted or not; 0 none */
static char key_char(int code, bool shift)
{
	static const char *const plain =
		"\0\0" "1234567890-=" "\0\0" "qwertyuiop[]" "\0\0" "asdfghjkl;'`" "\0\\" "zxcvbnm,./";
	static const char *const shifted =
		"\0\0" "!@#$%^&*()_+" "\0\0" "QWERTYUIOP{}" "\0\0" "ASDFGHJKL:\"~" "\0|" "ZXCVBNM<>?";

	if (code == KEY_SPACE)
		return ' ';
	if (code < 0 || code > KEY_SLASH)
		return 0;
	return (shift ? shifted : plain)[code];
}

/* A key of a USB keyboard into what has the text (a name, the editor) */
static void on_key(struct files *f, const struct gp_event *ev)
{
	lv_obj_t *ta = f->mode == M_NAME ? f->name_ta : f->mode == M_EDITOR ? f->ed_ta : NULL;
	char c;

	if (ev->code == KEY_LEFTSHIFT || ev->code == KEY_RIGHTSHIFT) {
		f->shift = ev->pressed;
		return;
	}
	if (ev->code == KEY_LEFTCTRL || ev->code == KEY_RIGHTCTRL) {
		f->ctrl = ev->pressed;
		return;
	}
	if (!ev->pressed || !ta)
		return;
	if (f->ctrl) {
		if (ev->code == KEY_S && f->mode == M_EDITOR)
			editor_save(f, false);
		return;
	}
	switch (ev->code) {
	case KEY_ESC:
		if (f->mode == M_NAME) {
			name_hide(f);
			set_mode(f, M_PANELS);
		} else if (f->ed_modified) {
			editor_ask(f);
		} else {
			editor_close(f);
		}
		return;
	case KEY_ENTER:
	case KEY_KPENTER:
		if (f->mode == M_NAME)
			name_done(f);
		else if (!f->ed_readonly)
			lv_textarea_add_char(ta, '\n');
		return;
	case KEY_BACKSPACE:
		if (f->mode == M_NAME || !f->ed_readonly)
			lv_textarea_delete_char(ta);
		return;
	case KEY_DELETE:
		if (f->mode == M_NAME || !f->ed_readonly)
			lv_textarea_delete_char_forward(ta);
		return;
	case KEY_LEFT:  lv_textarea_cursor_left(ta); return;
	case KEY_RIGHT: lv_textarea_cursor_right(ta); return;
	case KEY_UP:    lv_textarea_cursor_up(ta); return;
	case KEY_DOWN:  lv_textarea_cursor_down(ta); return;
	case KEY_HOME:
		if (f->mode == M_EDITOR)
			editor_line_edge(f, false);
		else
			lv_textarea_set_cursor_pos(ta, 0);
		return;
	case KEY_END:
		if (f->mode == M_EDITOR)
			editor_line_edge(f, true);
		else
			lv_textarea_set_cursor_pos(ta, LV_TEXTAREA_CURSOR_LAST);
		return;
	case KEY_PAGEUP:
	case KEY_PAGEDOWN:
		if (f->mode == M_EDITOR)
			editor_page(f, ev->code == KEY_PAGEDOWN);
		return;
	case KEY_TAB:
		if (f->mode == M_EDITOR && !f->ed_readonly)
			lv_textarea_add_char(ta, '\t');
		return;
	default:
		break;
	}
	c = key_char(ev->code, f->shift);
	if (c && (f->mode == M_NAME || !f->ed_readonly))
		lv_textarea_add_char(ta, (uint32_t)(unsigned char)c);
}

/* ---- the buttons ------------------------------------------------------------ */

static void panels_button(struct files *f, enum gp_button b)
{
	struct panel *p = &f->p[f->active];
	const struct file_entry *e = entry_of(p, p->cur);
	char path[PATH_MAX];

	switch (b) {
	case GP_UP:
		p->cur--;
		break;
	case GP_DOWN:
		p->cur++;
		break;
	case GP_L1:
		p->cur -= f->nrows - 1;
		break;
	case GP_R1:
		p->cur += f->nrows - 1;
		break;
	case GP_LEFT:
	case GP_RIGHT:
		f->active = !f->active;
		break;
	case GP_A:
		if (!e) {
			if (p->cur == 0 && strcmp(p->dir, "/"))
				go_up(p);
		} else if (files_join(path, sizeof(path), p->dir, e->name)) {
			if (!e->dir) {
				open_file(f, path, false);
				return;
			}
			enter(p, path, NULL);	/* drawn below */
		}
		break;
	case GP_B:
		if (!strcmp(p->dir, "/")) {
			gui_action_post(ACT_BACK, 0);
			return;
		}
		go_up(p);
		break;
	case GP_X:
		menu_show(f);
		return;
	case GP_Y:
		if (e) {
			int i = index_of_row(p, p->cur);

			p->marked[i] = !p->marked[i];
			p->nmarked += p->marked[i] ? 1 : -1;
		}
		p->cur++;
		break;
	default:
		return;
	}
	draw(f);
}

static void editor_button(struct files *f, enum gp_button b)
{
	if (f->ed_readonly && (b == GP_A || b == GP_X || b == GP_Y || b == GP_F1 || b == GP_START)) {
		ui_toast(tr(S_EDITOR_READ_ONLY_TOAST));	/* not silence */
		return;
	}
	if (b == GP_F1 || b == GP_START) {
		editor_save(f, false);
		return;
	}
	if (f->ed_kb) {
		switch (b) {
		case GP_B:
		case GP_Y:
			editor_kb(f, false);
			return;
		case GP_X:
			lv_textarea_delete_char(f->ed_ta);
			return;
		default:
			kb_button(f, b);
			return;
		}
	}
	switch (b) {
	case GP_UP:    lv_textarea_cursor_up(f->ed_ta); break;
	case GP_DOWN:  lv_textarea_cursor_down(f->ed_ta); break;
	case GP_LEFT:  lv_textarea_cursor_left(f->ed_ta); break;
	case GP_RIGHT: lv_textarea_cursor_right(f->ed_ta); break;
	case GP_L1:    editor_page(f, false); break;
	case GP_R1:    editor_page(f, true); break;
	case GP_A:
		lv_textarea_add_char(f->ed_ta, '\n');
		break;
	case GP_X:
		lv_textarea_delete_char(f->ed_ta);
		break;
	case GP_Y:
		editor_kb(f, true);
		break;
	case GP_B:
		if (f->ed_modified)
			editor_ask(f);
		else
			editor_close(f);
		break;
	default:
		break;
	}
}

static void on_input(const struct gp_event *ev, void *ud)
{
	struct files *f = ud;
	enum gp_button b = (enum gp_button)ev->code;

	if (ev->type == GP_EV_KEY) {
		on_key(f, ev);
		return;
	}
	if (ev->type != GP_EV_BUTTON || !ev->pressed)
		return;
	switch (f->mode) {
	case M_PANELS:
		panels_button(f, b);
		break;
	case M_MENU:
		if (b == GP_UP || b == GP_DOWN) {
			f->menu_cur = (f->menu_cur + (b == GP_UP ? f->menu_n - 1 : 1)) % f->menu_n;
			menu_draw(f);
		} else if (b == GP_A && !ev->repeat) {
			menu_choose(f);
		} else if ((b == GP_B || b == GP_X) && !ev->repeat) {
			menu_hide(f);
			set_mode(f, M_PANELS);
		}
		break;
	case M_CONFIRM:
		if (!ev->repeat && (b == GP_A || b == GP_B))
			ask_answer(f, b == GP_A);
		break;
	case M_NAME:
		if (b == GP_B && !ev->repeat) {
			name_hide(f);
			set_mode(f, M_PANELS);
		} else if ((b == GP_F1 || b == GP_START) && !ev->repeat) {
			name_done(f);
		} else if (b == GP_X) {
			lv_textarea_delete_char(f->name_ta);
		} else {
			kb_button(f, b);
		}
		break;
	case M_BUSY:
		if (b == GP_B && !ev->repeat)
			gui_action_post(ACT_FILES_CANCEL, 0);
		break;
	case M_EDITOR:
		editor_button(f, b);
		break;
	case M_EDITOR_ASK:
		if (ev->repeat || (b != GP_A && b != GP_X && b != GP_B))
			break;
		ask_hide(f);
		if (b == GP_A)
			editor_save(f, true);
		else if (b == GP_X)
			editor_close(f);
		else
			set_mode(f, M_EDITOR);
		break;
	case M_INFO:
		if (!ev->repeat && (b == GP_A || b == GP_B)) {
			ask_hide(f);
			set_mode(f, M_PANELS);
		}
		break;
	}
}

/* The keyboard's own OK and hide keys */
static void on_kb_event(lv_event_t *e)
{
	struct files *f = lv_event_get_user_data(e);

	if (lv_event_get_code(e) == LV_EVENT_READY && f->mode == M_NAME)
		name_done(f);
	else if (lv_event_get_code(e) == LV_EVENT_CANCEL) {
		if (f->mode == M_NAME) {
			name_hide(f);
			set_mode(f, M_PANELS);
		} else if (f->mode == M_EDITOR) {
			editor_kb(f, false);
		}
	}
}

/* ---- the screen ------------------------------------------------------------- */

/* Where a panel starts: the games, the data, else home or / */
static const char *start_dir(int which)
{
	static const char *const tries[2][3] = {
		{ "/games", NULL, "/" },
		{ "/data", NULL, "/" },
	};
	const char *home = getenv("HOME");
	struct stat st;

	for (int i = 0; i < 3; i++) {
		const char *d = tries[which][i] ? tries[which][i] : home;

		if (d && stat(d, &st) == 0 && S_ISDIR(st.st_mode))
			return d;
	}
	return "/";
}

/* The panels as they were left: the screen is made again when it comes
 * back (from the viewer, the task manager, home) */
static struct {
	bool set;
	int active;
	char dir[2][PATH_MAX];
	char name[2][FILES_NAME_MAX];
} kept;

static void keep(const struct files *f)
{
	kept.set = true;
	kept.active = f->active;
	for (int i = 0; i < 2; i++) {
		const struct file_entry *e = entry_of(&f->p[i], f->p[i].cur);

		snprintf(kept.dir[i], sizeof(kept.dir[i]), "%s", f->p[i].dir);
		snprintf(kept.name[i], sizeof(kept.name[i]), "%s", e ? e->name : "");
	}
#ifdef CONFIG_SCREEN_MEDIA
	media_select("");	/* from now on the viewer's last file */
#endif
}

/* Panel i where it was left, else where it starts */
static void restore(struct files *f, int i)
{
	struct stat st;
	const char *name = kept.name[i];

	if (!kept.set || stat(kept.dir[i], &st) < 0 || !S_ISDIR(st.st_mode)) {
		enter(&f->p[i], start_dir(i), NULL);
		return;
	}
#ifdef CONFIG_SCREEN_MEDIA
	/* on the file the viewer showed last, if it is in this directory */
	if (i == kept.active && media_selected()[0]) {
		char dir[PATH_MAX];

		files_parent(dir, sizeof(dir), media_selected());
		if (!strcmp(dir, kept.dir[i]))
			name = files_base(media_selected());
	}
#endif
	enter(&f->p[i], kept.dir[i], name);
}

static void on_watch(lv_timer_t *t)
{
	struct files *f = lv_timer_get_user_data(t);
	bool redraw = false;

	if (f->mode != M_PANELS)	/* not under a box that uses the entries */
		return;
	for (int i = 0; i < 2; i++)
		if (changed(&f->p[i])) {
			reload(&f->p[i]);
			redraw = true;
		}
	if (redraw)
		draw(f);
}

static void *files_init(lv_obj_t *parent, lv_obj_t **root)
{
	struct files *f = calloc(1, sizeof(*f));
	lv_area_t body, a;
	int32_t gap = ui_px(8), half;

	(void)parent;
	if (!f)
		return NULL;
	f->scr = lv_obj_create(NULL);
	screen_console_style(f->scr);
	f->bar = console_header(f->scr, LV_SYMBOL_DIRECTORY, tr(S_FILES));
	f->footer = footer_create(f->scr);
	f->row_h = lv_font_get_line_height(UI_FONT_SMALL) + ui_px(3);
	ui_body_area(&body);
	half = (lv_area_get_width(&body) - gap) / 2;
	for (int i = 0; i < 2; i++) {
		a = body;
		a.x1 = body.x1 + i * (half + gap);
		a.x2 = a.x1 + half - 1;
		panel_create(f, i, &a);
		restore(f, i);
	}
	f->active = kept.set ? kept.active : 0;
	f->job_seen = (unsigned)-1;
	f->watch = lv_timer_create(on_watch, WATCH_MS, f);
	lv_obj_update_layout(f->scr);
	set_mode(f, M_PANELS);
	view_input_grab(on_input, f);
	*root = f->scr;
	return f;
}

static void files_update(void *self, const struct gui_ctx *c, uint32_t changed)
{
	struct files *f = self;
	const struct files_progress *p = &c->files.progress;

	(void)changed;
	if (f->job_seen == (unsigned)-1) {	/* the first call: what was before */
		f->job_seen = c->files.job;
		return;
	}
	if (!f->waiting || c->files.job == f->job_seen)
		return;
	if (p->state == FILES_RUNNING) {
		draw_busy(f, p);
		return;
	}
	f->job_seen = c->files.job;
	job_end(f, p);
}

static void files_deinit(void *self)
{
	struct files *f = self;

	keep(f);
	view_input_release(f);
	lv_timer_delete(f->watch);
	if (f->waiting)	/* leaving while it runs: it stops */
		gui_action_post(ACT_FILES_CANCEL, 0);
	for (int i = 0; i < 2; i++) {
		free(f->p[i].e);
		free(f->p[i].marked);
	}
	free(f->pending);
	free(f->last);
	free(f);
}

const struct widget_ops files_screen = {
	.name = "files",
	.deps = CTX_FILES,
	.init = files_init,
	.update = files_update,
	.deinit = files_deinit,
};
