/*
 * Files: what the file manager does to the file systems (no toolkit).
 *
 * Reading is quick and done where it is needed (the view lists a
 * directory, opens a text). Everything that changes a file system is a
 * job (struct files_job: copy, move, delete, a new directory or file, a new
 * name, a text saved), and so is what may take long without writing (the
 * size of a directory): the view posts it as ACT_FILES, control's ctl_files
 * runs it in a thread of its own with files_run() and puts its progress
 * into the context (CTX_FILES).
 */
#pragma once

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

#define FILES_NAME_MAX 256

struct file_entry {
	char name[FILES_NAME_MAX];
	bool dir;		/* a directory, or a link to one */
	bool link;		/* a symbolic link */
	uint64_t size;
	bool sized;		/* a directory whose size was counted (FILES_SIZE): */
	uint64_t tree_size;	/* ...what is in it, apparent bytes */
	time_t mtime;
	mode_t mode;
};

/* The entries of dir but . and .., the directories first, then by name
 * without case. The number of them, or -errno; *out is malloc()ed (free()) */
int files_list(const char *dir, struct file_entry **out);

/* dir/name into buf; false if it does not fit */
bool files_join(char *buf, size_t size, const char *dir, const char *name);
/* The directory path is in ("/a/b" -> "/a", "/a" -> "/"), into buf */
void files_parent(char *buf, size_t size, const char *path);
/* The last part of path ("/a/b" -> "b") */
const char *files_base(const char *path);
/* Whether path is dir or inside it (copying a directory into itself) */
bool files_inside(const char *path, const char *dir);

/* A text file whole, for the editor: 0, -EFBIG longer than max, -EILSEQ not
 * text (a NUL byte), -errno; *text malloc()ed, NUL-terminated */
int files_read_text(const char *path, size_t max, char **text, size_t *len);

/*
 * The encoding of a text the editor opens (B11: no letter lost). UTF-8 (or
 * plain ASCII) as it is; else Windows-1251 when it reads as Russian in it
 * (files.c files_text_encoding(), B-2's review 5: no NUL or 0x98, a Russian
 * word, every word in lower case or capitalised and at most half the
 * letters capitals, or a title all in capitals that reads more Russian so
 * than as KOI8-R; no letter of another language or MacCyrillic's capital
 * in a word): the Russian games' files. Anything else is not taken
 * (Latin-1, KOI8-R, CP866, MacCyrillic, ISO-8859-5 as far as their bytes
 * are not Windows-1251's own spelling of the text; binary; a text too short
 * to tell, "Да"). files_cp1251_to_utf8() and back:
 * a text opened and saved unchanged is the same bytes; NULL from
 * files_utf8_to_cp1251() if a character has no byte in it (or no memory).
 */
enum files_text_enc { FILES_TEXT_UTF8, FILES_TEXT_CP1251, FILES_TEXT_OTHER };
enum files_text_enc files_text_encoding(const char *s, size_t n);
bool files_utf8_valid(const char *s, size_t n);
char *files_cp1251_to_utf8(const char *s, size_t n, size_t *out);
char *files_utf8_to_cp1251(const char *s, size_t n, size_t *out);

enum files_op {
	FILES_COPY,	/* src[] into dir */
	FILES_MOVE,	/* src[] into dir (renamed; copied and deleted across file systems) */
	FILES_DELETE,	/* src[], directories with all in them */
	FILES_MKDIR,	/* dir/name */
	FILES_MKFILE,	/* dir/name, empty */
	FILES_RENAME,	/* src[0] to name, in its directory */
	FILES_SAVE,	/* text into the file dir (written beside it, then renamed over it) */
	FILES_SIZE,	/* src[] counted, nothing written: what is in them (below) */
};

/* A job: one malloc() block (the sources and the text inside it) */
struct files_job {
	size_t size;		/* of the block */
	enum files_op op;
	bool overwrite;		/* COPY, MOVE: replace what is there of the same name */
	bool card_rw;		/* may write onto the games card (files_job_on_card()) */
	bool install_lock;	/* under game-install's lock (ctl_files): a game's folder
				 * deleted, not while an install or the site's delete runs */
	bool game_saves;	/* DELETE of a game's saves: each source checked by the saves'
				 * guard (ctl_files, game_saves_ok(), name: the game_def's id)
				 * in the job's thread right before */
	bool game_folder;	/* DELETE of a game's own folder: each source checked by
				 * the guard (ctl_files, game_folder_ok()) in the job's
				 * thread right before; its description (game.ini, wine.ini)
				 * deleted last, after all the rest went: a failure leaves the
				 * game seen, deleted again from its options */
	char dir[PATH_MAX];
	char name[FILES_NAME_MAX];
	char *text;		/* SAVE: inside the block */
	size_t len;
	int n;			/* sources: files_job_src() */
	size_t src_off[];	/* each one's place after the offsets (as long as it is) */
};

/* A job of the n paths src (copied, as many as there are: a directory's
 * every entry) and a text of len bytes (copied, NUL ended) */
struct files_job *files_job_new(enum files_op op, const char *const *src, int n, const char *text,
				size_t len);
/* Its source i, 0 <= i < n */
static inline const char *files_job_src(const struct files_job *j, int i)
{
	return (const char *)(j->src_off + j->n) + j->src_off[i];
}
/* A copy of it (one block) */
struct files_job *files_job_dup(const struct files_job *j);

/*
 * The games card (/usr/sbin/games-mount): its partitions are mounted
 * read-only, each on a directory listed in FILES_CARD_STATE ("device
 * directory", a line each). A job with card_rw writes to them all the
 * same: each one it writes to that is read-only is remounted writable for
 * the job and read-only again after it. Without card_rw it fails (EROFS).
 */
#define FILES_CARD_STATE "/run/games/mounted"
/* The job would write onto a partition of the card that is read-only now
 * (the screen asks before it sets card_rw) */
bool files_job_on_card(const struct files_job *j);
/* path (a file or directory, there or to be made) is on a partition of
 * the card that is read-only now: it can be written with card_rw */
bool files_card_ro(const char *path);
/* For tests: another state file, the read-only test and the remount (0 or
 * -errno); NULL each for FILES_CARD_STATE, statvfs(), mount -o remount */
struct files_card_ops {
	const char *state;
	bool (*ro)(const char *dir);
	int (*remount)(const char *dir, bool rw);
};
void files_card_test(const struct files_card_ops *ops);
/* The partition on dir (the card's mount point, "/games") is made writable
 * through cmd (/usr/sbin/card-rw): "cmd begin PID" before a job writes on
 * it, "cmd end PID" after (each begin that succeeded has its end, the job
 * failed or cancelled too). Every job that writes there begins, the card
 * writable now or not (another writer's end must not make it read-only
 * under this job); without card_rw a job begins only if it is writable
 * now. NULL cmd: remounted by the job itself as above. */
void files_card_rw(const char *cmd, const char *dir);

enum files_state {
	FILES_IDLE,
	FILES_RUNNING,
	FILES_DONE,
	FILES_FAILED,		/* err says why, failed what */
	FILES_CANCELLED,
};

/*
 * FILES_SIZE counts as a file manager's "properties": bytes_done is the sum
 * of the sizes of the files (and links: their own size) in the sources,
 * the directories' own not; disk_bytes the space all of it takes (blocks,
 * the directories' too); files_done the files, dirs the directories (a
 * source among them). A source that is a link is followed, links below it
 * are not; what is mounted inside a source is not counted (du -x); a file
 * with more hard links is counted once. unreadable: entries that could not
 * be read (a directory not allowed), the sums are then short of what is
 * there. The totals are not known (0).
 */
struct files_progress {
	enum files_state state;
	enum files_op op;
	uint64_t bytes_done, bytes_total;
	int files_done, files_total;
	uint64_t disk_bytes;	/* SIZE */
	int dirs, unreadable;	/* SIZE */
	int err;		/* errno of the failure */
	char current[64];	/* the name worked on, cut */
	char failed[192];	/* ...the one that failed (DELETE: its path inside the source) */
};

/* files_progress.err of a DELETE of a game's folder the guard refused
 * (ctl_files, game_folder_ok()): nothing deleted (EXDEV: no unlink or rmdir
 * gives it) */
#define FILES_ERR_NOT_GAME EXDEV

typedef void (*files_progress_cb)(const struct files_progress *p, void *ud);

/* Runs the job (any thread): cb with the progress at most every
 * FILES_PROGRESS_MS and once at the end; stops when *cancel turns true */
#define FILES_PROGRESS_MS 100
void files_run(const struct files_job *j, files_progress_cb cb, void *ud, const volatile bool *cancel);
