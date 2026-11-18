/*
 * The task manager's readings (services/tasks.c): every thread of every
 * process with its share of a CPU and the core it ran on last, the
 * processes with their CPU, memory and GPU time, and how busy the GPU is.
 * From procfs: /proc/<pid>/task/<tid>/stat for the threads, the fdinfo
 * of the processes' DRM files (drm-engine-*: the GPU time of each client)
 * for the GPU. Panfrost counts that time only while its "profiling" is on:
 * tasks_open() switches it on, tasks_close() back to what it was. Loads
 * are taken between two samples: the first one has them unknown (-1).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define TASKS_MAX_THREADS 64	/* the busiest ones */
#define TASKS_MAX_PROCS 32
#define TASKS_NAME 16		/* comm: 15 characters and the end */

struct task_thread {
	char name[TASKS_NAME];		/* the thread's */
	char proc[TASKS_NAME];		/* its process's */
	int pid, tid;
	int cpu;		/* percent of one CPU, -1 unknown */
	int core;		/* the CPU it ran on last */
	char state;		/* R running, S sleeping, D disk, Z, T, I idle... */
};

struct task_proc {
	char name[TASKS_NAME];
	int pid;
	int cpu;		/* percent of one CPU (its threads added up), -1 unknown */
	int gpu;		/* percent of the GPU's time, -1 unknown or no GPU client */
	int threads;
	uint32_t rss_mb;
	bool kernel;		/* a kernel thread */
};

struct tasks_info {
	int nprocs_total, nthreads_total;	/* all there are */
	int running;		/* threads in state R */
	int gpu;		/* percent the GPU is busy (its busiest engine), -1 unknown */
	int nthreads;
	struct task_thread threads[TASKS_MAX_THREADS];	/* the busiest first */
	int nprocs;
	struct task_proc procs[TASKS_MAX_PROCS];	/* the same */
};

struct tasks;

/* root: prefix for /proc and /sys (tests), NULL or "" for the real ones */
struct tasks *tasks_open(const char *root);
void tasks_close(struct tasks *t);
/* now: now_ms(); loads are over the time since the previous sample */
void tasks_sample(struct tasks *t, uint64_t now, struct tasks_info *out);
