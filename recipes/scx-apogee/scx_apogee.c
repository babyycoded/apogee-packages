/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Загрузчик scx_apogee. Задаёт настройки, сообщает планировщику соседей по физическим ядрам
 * и номера групп game.slice и session.slice всех пользователей. Номера перечитываются дважды
 * в секунду: systemd удаляет пустой slice и создаёт его заново уже с другим номером.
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
/* /sys/fs/cgroup/user.slice/user-N.slice/user@N.service/<имя>.slice: четвёртый уровень от корня */
#define SLICE_GLOB	"/sys/fs/cgroup/user.slice/user-*.slice/user@*.service/%s.slice"
#define SLICE_LEVEL	4

const char help_fmt[] =
"scx_apogee: планировщик процессора Apogee (классы по группам game.slice и session.slice).\n"
"\n"
"Использование: %s [-s мкс] [-w вес] [-b мкс] [-H мкс] [-M маска] [-S] [-P] [-G] [-i сек] [-v]\n"
"\n"
"  -s мкс   квант (по умолчанию 1000)\n"
"  -w вес   вес класса игры против 100 у остальных программ (по умолчанию 1000)\n"
"  -b мкс   сколько поток рабочего стола работает без сна, оставаясь первым (по умолчанию 4000)\n"
"  -H мкс   с какого рабочего отрезка поток игры занимает ядро целиком (по умолчанию 200)\n"
"  -M маска что положено главному (самому занятому) потоку игры (сумма, по умолчанию 0):\n"
"           1  поток стола или ядра вытесняет главный поток, только если других потоков игры\n"
"              на процессорах нет; фон берёт свою долю не на его процессоре\n"
"           2  главный поток не ждёт за рабочими потоками своей игры: не уступает им процессор\n"
"              в конце кванта, а проснувшись или потеряв процессор, занимает процессор того из\n"
"              них, кто работает дольше всех\n"
"           4  только находить главный поток и считать, сколько раз его вытеснил стол (main_hit)\n"
"  -S       не придерживать соседний логический процессор под поток игры\n"
"  -P       проснувшийся поток стола или обычной программы не вытесняет поток своего класса,\n"
"           а ждёт конца его кванта\n"
"  -G       вытеснять при пробуждении и внутри класса игры (по умолчанию там выключено)\n"
"  -i сек   печатать счётчики с таким шагом\n"
"  -v       сообщения libbpf\n"
"  -h       эта справка\n";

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

/* Сосед процессора по физическому ядру из sysfs, -1 если SMT нет или процессор выключен. */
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
	/* «0-1» или «0,4»: при двух потоках на ядро формы равнозначны */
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
		/* номер группы в cgroup v2 совпадает с номером её каталога */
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
	/* По новому номеру поколения планировщик заново определит класс каждого потока. */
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
		fprintf(stderr, "квант и вес игры должны быть больше нуля\n");
		return 1;
	}

	/* Номера классов те же, что в enum apogee_cls: стол 0, игра 1, остальное 2. */
	if (no_preempt)
		skel->rodata->wake_preempt = 0;
	else if (game_preempt)
		skel->rodata->wake_preempt |= 1U << 1;
	SCX_OPS_LOAD(skel, apogee_ops, scx_apogee, uei);
	refresh_cgids(skel);
	link = SCX_OPS_ATTACH(skel, apogee_ops, scx_apogee);
	sd_notify(0, "READY=1");	/* служба считается запущенной, только когда ядро приняло планировщик */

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

	/* Коды от 1024 (SCX_EXIT_ERROR) значат сбой: по ним служба переходит на запасной планировщик. SysRq+S сюда не входит. */
	thrown = UEI_EXITED(skel, uei) >= 1024;
	bpf_link__destroy(link);
	ecode = UEI_REPORT(skel, uei);
	scx_apogee__destroy(skel);

	if (UEI_ECODE_RESTART(ecode))
		goto restart;
	return thrown;
}
