/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Loader for scx_apogee. Applies the settings, tells the scheduler which CPUs share a physical core
 * and the ids of every user's game.slice and session.slice cgroups. The ids are re-read twice a
 * second: systemd removes an empty slice and recreates it with a different id.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <libgen.h>
#include <glob.h>
#include <sys/stat.h>
#include <bpf/bpf.h>
#include <systemd/sd-daemon.h>
#include <scx/common.h>
#include "scx_apogee.bpf.skel.h"

#define MAX_CPUS	256
#define MAX_CGIDS	8
/* /sys/fs/cgroup/user.slice/user-N.slice/user@N.service/<name>.slice: the fourth level from the root */
#define SLICE_GLOB	"/sys/fs/cgroup/user.slice/user-*.slice/user@*.service/%s.slice"
#define SLICE_LEVEL	4

const char help_fmt[] =
"scx_apogee: the Apogee CPU scheduler (classes come from the game.slice and session.slice cgroups).\n"
"\n"
"Usage: %s [-s us] [-w weight] [-b us] [-H us] [-M mask] [-S] [-P] [-G] [-i sec] [-v]\n"
"\n"
"  -s us    time slice (default 1000)\n"
"  -w wt    weight of the game class against 100 for other programs (default 1000)\n"
"  -b us    how long a desktop thread may run without sleep and stay first (default 4000)\n"
"  -H us    burst length from which a game thread gets a whole core (default 200)\n"
"  -M mask  what the main (busiest) game thread is entitled to (sum, default 0):\n"
"           1  a desktop or kernel thread preempts the main thread only if no other game thread\n"
"              is on a CPU; background work does not take its share on the main thread's CPU\n"
"           2  the main thread does not wait behind worker threads of its game: it keeps the CPU\n"
"              when its slice ends and, woken or displaced, takes the CPU of the one that has\n"
"              been running longest\n"
"           4  only find the main thread and count how often the desktop preempted it (main_hit)\n"
"  -S       do not hold the sibling logical CPU for a game thread\n"
"  -P       a woken desktop or ordinary thread waits for the slice of a same-class thread\n"
"           instead of preempting it\n"
"  -G       preempt on wakeup within the game class too (off by default)\n"
"  -i sec   print counters at this interval\n"
"  -v       libbpf messages\n"
"  -h       this help\n";

static const char *stat_names[] = {
	"direct", "enq_session", "enq_game", "enq_rest", "pinned",
	"preempt", "evict", "reserved", "owed", "demoted", "wake_preempt", "main_keep", "main_wake", "main_hit", "keep",
};

#define NR_STATS_MAX (sizeof(stat_names) / sizeof(stat_names[0]))

static bool verbose;
static volatile int exit_req;

static int libbpf_print_fn(enum libbpf_print_level level, const char *format, va_list args)
{
	if (level == LIBBPF_DEBUG && !verbose)
		return 0;
	return vfprintf(stderr, format, args);
}

static void sigint_handler(int sig)
{
	exit_req = 1;
}

/* The CPU's sibling on the same physical core, from sysfs; -1 without SMT or if the CPU is offline. */
static int read_sibling(int cpu)
{
	char path[128], buf[64];
	int a, b, sib = -1;
	char sep;
	FILE *f;

	snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list", cpu);
	f = fopen(path, "r");
	if (!f)
		return -1;
	/* "0-1" or "0,4": with two threads per core the two forms are equivalent */
	if (fgets(buf, sizeof(buf), f) && sscanf(buf, "%d%c%d", &a, &sep, &b) == 3 && (sep == '-' || sep == ','))
		sib = cpu == a ? b : cpu == b ? a : -1;
	fclose(f);
	return sib;
}

static int read_cgids(const char *slice, __u64 *out)
{
	char pattern[160];
	struct stat st;
	glob_t g;
	int n = 0;

	memset(out, 0, sizeof(*out) * MAX_CGIDS);
	snprintf(pattern, sizeof(pattern), SLICE_GLOB, slice);
	if (glob(pattern, 0, NULL, &g) == 0) {
		/* a cgroup v2 id is the inode number of its directory */
		for (size_t i = 0; i < g.gl_pathc && n < MAX_CGIDS; i++)
			if (stat(g.gl_pathv[i], &st) == 0)
				out[n++] = st.st_ino;
	}
	globfree(&g);
	return n;
}

static void refresh_cgids(struct scx_apogee *skel)
{
	__u64 game[MAX_CGIDS], session[MAX_CGIDS];

	read_cgids("game", game);
	read_cgids("session", session);
	if (!memcmp(game, skel->bss->game_cgids, sizeof(game)) &&
	    !memcmp(session, skel->bss->session_cgids, sizeof(session)))
		return;
	memcpy(skel->bss->game_cgids, game, sizeof(game));
	memcpy(skel->bss->session_cgids, session, sizeof(session));
	/* A new generation number makes the scheduler work out every thread's class again. */
	__sync_fetch_and_add(&skel->bss->cgid_gen, 1);
}

int main(int argc, char **argv)
{
	struct scx_apogee *skel;
	struct bpf_link *link;
	__u64 ecode, prev[NR_STATS_MAX] = {};
	int opt, interval = 0, ticks = 0;
	bool no_preempt = false, game_preempt = false, thrown;

	libbpf_set_print(libbpf_print_fn);
	signal(SIGINT, sigint_handler);
	signal(SIGTERM, sigint_handler);
restart:
	optind = 1;
	skel = SCX_OPS_OPEN(apogee_ops, scx_apogee);

	for (int cpu = 0; cpu < MAX_CPUS; cpu++)
		skel->rodata->sibling[cpu] = read_sibling(cpu);
	skel->rodata->slice_level = SLICE_LEVEL;

	while ((opt = getopt(argc, argv, "s:w:b:H:M:SPGi:vh")) != -1) {
		switch (opt) {
		case 's':
			skel->rodata->slice_ns = strtoull(optarg, NULL, 0) * 1000;
			if (skel->rodata->slice_min_ns > skel->rodata->slice_ns / 2)
				skel->rodata->slice_min_ns = skel->rodata->slice_ns / 2;
			break;
		case 'w':
			skel->rodata->game_weight = strtoul(optarg, NULL, 0);
			break;
		case 'b':
			skel->rodata->session_budget_ns = strtoull(optarg, NULL, 0) * 1000;
			break;
		case 'H':
			skel->rodata->hot_ns = strtoull(optarg, NULL, 0) * 1000;
			break;
		case 'M':
			skel->rodata->main_flags = strtoul(optarg, NULL, 0);
			break;
		case 'S':
			skel->rodata->smt_reserve = false;
			break;
		case 'P':
			no_preempt = true;
			break;
		case 'G':
			game_preempt = true;
			break;
		case 'i':
			interval = atoi(optarg);
			break;
		case 'v':
			verbose = true;
			break;
		default:
			fprintf(stderr, help_fmt, basename(argv[0]));
			return opt != 'h';
		}
	}
	if (!skel->rodata->slice_ns || !skel->rodata->game_weight) {
		fprintf(stderr, "the slice and the game weight must be greater than zero\n");
		return 1;
	}

	/* Class numbers match enum apogee_cls: session 0, game 1, rest 2. */
	if (no_preempt)
		skel->rodata->wake_preempt = 0;
	else if (game_preempt)
		skel->rodata->wake_preempt |= 1U << 1;
	SCX_OPS_LOAD(skel, apogee_ops, scx_apogee, uei);
	refresh_cgids(skel);
	link = SCX_OPS_ATTACH(skel, apogee_ops, scx_apogee);
	sd_notify(0, "READY=1");	/* the service counts as started only once the kernel has accepted the scheduler */

	while (!exit_req && !UEI_EXITED(skel, uei)) {
		refresh_cgids(skel);
		if (interval && ++ticks >= interval * 2) {
			ticks = 0;
			for (int i = 0; i < NR_STATS_MAX; i++) {
				__u64 v = skel->bss->stats[i];

				printf("%s=%llu ", stat_names[i], (unsigned long long)(v - prev[i]));
				prev[i] = v;
			}
			if (skel->rodata->main_flags)
				printf("main=%u util=%u%%", skel->bss->main_pid, skel->bss->main_util * 100 / 1024);
			printf("\n");
			fflush(stdout);
		}
		usleep(500000);
	}

	/* Codes from 1024 (SCX_EXIT_ERROR) mean a failure: the service then switches to the fallback scheduler. SysRq+S is not one of them. */
	thrown = UEI_EXITED(skel, uei) >= 1024;
	bpf_link__destroy(link);
	ecode = UEI_REPORT(skel, uei);
	scx_apogee__destroy(skel);

	if (UEI_ECODE_RESTART(ecode))
		goto restart;
	return thrown;
}
