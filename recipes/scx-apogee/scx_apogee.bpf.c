/* SPDX-License-Identifier: GPL-2.0 */
/*
 * scx_apogee: the Apogee CPU scheduler, built on sched_ext.
 *
 * General purpose schedulers guess which thread matters from its behaviour. Apogee knows:
 * a game lives in the game.slice cgroup (game-scope.conf and the game-bridge service of the
 * apogee-tune package put it there); the compositor, audio and the shell live in session.slice.
 * The scheduler takes a thread's class from its cgroup and does three things others do not:
 *
 *   1. Three classes. "Session" (session.slice and kernel threads) goes first, but only while a
 *      thread runs briefly: after session_budget_ns without sleep it is treated as a game. "Game"
 *      and "rest" share a busy CPU by weight (10:1 by default); spare time goes to whoever needs it.
 *   2. A game thread never waits for someone else's slice: with no idle CPU it preempts background work.
 *   3. A whole core for a hot game thread. Two threads on one physical core (SMT) share its
 *      execution units. While a game thread is computing, background work is kept off the sibling
 *      logical CPU, except for the share its weight entitles it to.
 *
 * Within a class the order is virtual time corrected by burst length: whoever runs briefly
 * comes earlier. A woken session or ordinary thread does not wait for the slice of a same-class
 * thread that would stand behind it in the queue (measured 2026-11-29: without this an ordinary
 * program woke up in 0.2-0.66 ms under a background build, against 0.06 ms with the kernel's
 * default scheduler).
 *
 * Loader: scx_apogee.c. It also reports cgroup ids (they change when a slice is recreated).
 */
#include <scx/common.bpf.h>

char _license[] SEC("license") = "GPL";

UEI_DEFINE(uei);

enum apogee_cls {
	CLS_SESSION,
	CLS_GAME,
	CLS_REST,
	NR_CLS,
	CLS_NONE = NR_CLS,	/* the CPU is idle */
};

#define DSQ_OF(cls)	(0x100 + (cls))
#define MAX_CPUS	256
#define MAX_CGIDS	8

enum apogee_stat {
	ST_DIRECT,		/* a woken thread got an idle CPU right away */
	ST_ENQ_SESSION,
	ST_ENQ_GAME,
	ST_ENQ_REST,
	ST_PINNED,		/* the thread is pinned to one CPU: it bypasses the shared queues */
	ST_PREEMPT,		/* background work preempted for the session or a game */
	ST_EVICT,		/* background work evicted from the sibling of a hot game thread */
	ST_RESERVED,		/* CPU left empty: its sibling is busy with a game */
	ST_OWED,		/* background work got a CPU ahead of the game, within its share */
	ST_DEMOTED,		/* a session thread used up its short burst and is treated as a game */
	ST_WAKE_PREEMPT,	/* a woken thread preempted a same-class thread that would stand behind it */
	ST_MAIN_KEEP,		/* the main game thread stayed on its CPU although others waited in the game queue */
	ST_MAIN_WAKE,		/* the main game thread, woken or displaced, took the CPU of another thread of the game */
	ST_MAIN_HIT,		/* the session preempted the main game thread: no other game thread was on a CPU */
	ST_KEEP,		/* slice extended in place: nobody else to run on this CPU */
	ST_NR,
};

/* Settings, filled in by the loader before the program is loaded. */
const volatile u64 slice_ns = 1000000;		/* time slice */
const volatile u64 slice_min_ns = 250000;	/* smallest slice when the queue is long */
const volatile u64 session_budget_ns = 4000000;	/* how long a session thread may run without sleep and stay first */
const volatile u64 hot_ns = 200000;		/* burst length from which a game thread counts as hot */
const volatile u32 game_weight = 1000;		/* weight of the game class against 100 for the rest */
const volatile bool smt_reserve = true;
/*
 * Wakeup preemption within a class, one bit per class. On by default for the session and the rest.
 * Off within the game class: measurements on 2026-11-29 showed that game threads preempting each
 * other lose more than they gain (Cyberpunk under load 93.9 FPS against 94.7; Minecraft in flight
 * 1% low 230 against 251).
 */
const volatile u32 wake_preempt = (1U << CLS_SESSION) | (1U << CLS_REST);
/*
 * The main game thread: the busiest one, which decides the frame time (in Minecraft, the render
 * thread). What it is entitled to is set by the main_flags mask (option -M), 0 turns it all off:
 *   MAIN_SPARE  a session or kernel thread that needs a game's CPU takes the one running another
 *               game thread and touches the main one only if there are no others; background work
 *               taking its share does not take it on the main thread's CPU either. Measured 2026-11-29
 *               (Minecraft in flight, series M and N): the session preempts the game about 1100 times a
 *               second; without the rule one in ten hits the main thread, with it 2 a second;
 *   MAIN_NOWAIT the main thread does not wait behind worker threads of its own game. When its slice
 *               ends and somebody waits in the game queue, it carries on: other CPUs pick them up.
 *               Woken or displaced while all CPUs are busy, it immediately takes the CPU of the
 *               thread of its game that has been running longest. General preemption within the
 *               game class (-G) was rejected by measurements: worker threads preempt each other.
 *               Here only one thread preempts.
 */
#define MAIN_SPARE	(1U << 0)
#define MAIN_NOWAIT	(1U << 1)
#define MAIN_COUNT	(1U << 2)	/* only find the main thread and count how often the session preempted it */
/*
 * Tried and removed (series Q, 2026-11-30): waking the main thread on its previous CPU even when the
 * sibling logical CPU is busy. The render thread waits for a CPU as long as before (2.5% against 2.6%),
 * and 1% low is the same (247 against 247).
 */
const volatile u32 main_flags = 0;
const volatile u32 slice_level = 4;		/* depth of game.slice and session.slice in the cgroup tree */
const volatile s32 sibling[MAX_CPUS];		/* sibling on the same physical core, -1 if there is none */

/* Cgroup ids; the loader updates them on the fly and bumps cgid_gen. */
u64 game_cgids[MAX_CGIDS];
u64 session_cgids[MAX_CGIDS];
u32 cgid_gen;

u64 stats[ST_NR];

struct cpu_state {
	u32 cls;	/* class of the thread now on the CPU */
	u32 hot;	/* a hot game thread is on the CPU */
	u64 vt;		/* the thread's virtual time at the moment it got the CPU */
	u64 bonus;	/* its burst length correction: the place in the queue is vt + bonus */
	u64 since;	/* when it got the CPU */
	u64 burst;	/* its usual burst length */
	u32 main;	/* the main game thread is on the CPU */
};
static struct cpu_state cpus[MAX_CPUS];

static u64 vnow[NR_CLS];	/* virtual clock of each class */
static u64 cvt[NR_CLS];		/* time used by a class, scaled by its weight: the game/rest split */

struct task_ctx {
	u64 cg;		/* cgroup base_cls was computed for */
	u32 gen;
	u32 base_cls;	/* class by cgroup */
	u32 run_cls;	/* class the thread was queued with */
	u32 vcls;	/* the class whose clock vtime follows */
	u64 vtime;
	u64 dl;		/* place in the class queue: vtime plus the burst length correction */
	u64 last_run;
	u64 burst_ns;	/* how long the thread has run since it last slept */
	u64 burst_ema;	/* usual length of such a burst */
	u64 win_start;	/* start of the window used to measure the thread's load */
	u64 win_run;	/* how long it ran within that window */
	u32 util;	/* load over the previous window, 1024 = a whole CPU */
};

/* The main game thread: who it is, its load and when that was last computed. */
#define MAIN_WIN_NS	(50ULL * 1000 * 1000)	/* load measurement window */
#define MAIN_STALE_NS	(250ULL * 1000 * 1000)	/* a main thread silent for this long gives way to any other */
u32 main_pid;
u32 main_util;
u64 main_seen;

struct {
	__uint(type, BPF_MAP_TYPE_TASK_STORAGE);
	__uint(map_flags, BPF_F_NO_PREALLOC);
	__type(key, int);
	__type(value, struct task_ctx);
} task_ctxs SEC(".maps");

static void stat_inc(u32 idx)
{
	if (idx < ST_NR)
		__sync_fetch_and_add(&stats[idx], 1);
}

/*
 * barrier_var keeps the compiler from dropping the bounds check: it works out on its own that the CPU
 * number is below MAX_CPUS, but the kernel verifier cannot see that.
 */
static struct cpu_state *cpu_state(s32 cpu)
{
	u32 idx = cpu;

	barrier_var(idx);
	if (idx >= MAX_CPUS)
		return NULL;
	return &cpus[idx];
}

static s32 sibling_of(s32 cpu)
{
	u32 idx = cpu;

	barrier_var(idx);
	if (idx >= MAX_CPUS)
		return -1;
	return sibling[idx];
}

static u32 nr_cpus(void)
{
	u32 nr = scx_bpf_nr_cpu_ids();

	return nr < MAX_CPUS ? nr : MAX_CPUS;
}

/* Background work is owed its share: its weighted usage lags behind the game's. */
static bool rest_owed(void)
{
	return time_before(cvt[CLS_REST], cvt[CLS_GAME]);
}

/* The CPU is held for a game: a game thread is computing on the sibling logical CPU of the core. */
static bool is_reserved(s32 cpu)
{
	struct cpu_state *sc;

	if (!smt_reserve)
		return false;
	sc = cpu_state(sibling_of(cpu));
	return sc && sc->hot;
}

static bool rest_allowed(s32 cpu)
{
	return !is_reserved(cpu) || rest_owed();
}

static u32 class_by_cgroup(struct task_struct *p)
{
	struct cgroup *cg = BPF_CORE_READ(p, cgroups, dfl_cgrp);
	struct cgroup *anc = NULL;
	u64 id;
	int i;

	if (!cg || BPF_CORE_READ(cg, level) < slice_level)
		return CLS_REST;
	bpf_core_read(&anc, sizeof(anc), &cg->ancestors[slice_level]);
	if (!anc)
		return CLS_REST;
	id = BPF_CORE_READ(anc, kn, id);
	if (!id)
		return CLS_REST;
	bpf_for(i, 0, MAX_CGIDS) {
		if (game_cgids[i] == id)
			return CLS_GAME;
		if (session_cgids[i] == id)
			return CLS_SESSION;
	}
	return CLS_REST;
}

/* The thread's class for the next time it is queued. */
static u32 task_cls(struct task_struct *p, struct task_ctx *tc)
{
	u64 cg = (u64)BPF_CORE_READ(p, cgroups, dfl_cgrp);

	if (tc->cg != cg || tc->gen != cgid_gen) {
		tc->cg = cg;
		tc->gen = cgid_gen;
		tc->base_cls = (p->flags & PF_KTHREAD) ? CLS_SESSION : class_by_cgroup(p);
	}
	if (tc->base_cls == CLS_SESSION && tc->burst_ns > session_budget_ns) {
		stat_inc(ST_DEMOTED);
		return CLS_GAME;
	}
	return tc->base_cls;
}

static bool main_rule(void)
{
	return main_flags;
}

static bool is_main(struct task_struct *p)
{
	return main_rule() && (u32)p->pid == main_pid;
}

/*
 * Thread load over the window and the choice of the main game thread: a thread noticeably busier than
 * the current main one (by an eighth) takes over, or any game thread if the main one is gone.
 */
static void note_util(struct task_struct *p, struct task_ctx *tc, u64 delta, u64 now)
{
	u64 span;

	tc->win_run += delta;
	if (!tc->win_start)
		tc->win_start = now - delta;
	span = now - tc->win_start;
	if (span < MAIN_WIN_NS)
		return;
	tc->util = (u32)(tc->win_run * 1024 / span);
	tc->win_run = 0;
	tc->win_start = now;

	if (tc->base_cls != CLS_GAME)
		return;
	if ((u32)p->pid == main_pid) {
		main_util = tc->util;
		main_seen = now;
	} else if (now - main_seen > MAIN_STALE_NS || tc->util > main_util + main_util / 8) {
		main_pid = (u32)p->pid;
		main_util = tc->util;
		main_seen = now;
	}
}

static u64 task_slice(u32 cls)
{
	u64 nr = scx_bpf_dsq_nr_queued(DSQ_OF(cls));
	u64 slice = slice_ns / (nr + 1);

	return slice > slice_min_ns ? slice : slice_min_ns;
}

/* Usual burst length of the thread; the current one if it has already run for longer. */
static u64 task_burst(struct task_ctx *tc)
{
	return tc->burst_ema > tc->burst_ns ? tc->burst_ema : tc->burst_ns;
}

/*
 * The thread's place in the class queue. Computed every time it is queued, even when it goes to a CPU
 * past the shared queue: woken threads are later compared with this number.
 */
static u64 task_deadline(struct task_struct *p, struct task_ctx *tc, u32 cls)
{
	u64 vtime, bonus;

	if (cls >= NR_CLS)
		return 0;
	if (tc->vcls != cls) {
		tc->vcls = cls;
		tc->vtime = vnow[cls];
	}
	/* A thread that slept saves up no more than one slice of credit. */
	vtime = tc->vtime;
	if (time_before(vtime, vnow[cls] - slice_ns))
		vtime = vnow[cls] - slice_ns;
	tc->vtime = vtime;

	/* Whoever usually runs briefly goes earlier; the correction is capped, so the queue starves nobody. */
	bonus = task_burst(tc);
	if (bonus > 4 * slice_ns)
		bonus = 4 * slice_ns;
	tc->dl = vtime + scale_by_task_weight_inverse(p, bonus);
	return tc->dl;
}

static void set_cpu_state(s32 cpu, u32 cls, bool hot)
{
	struct cpu_state *c = cpu_state(cpu);
	s32 sib = sibling_of(cpu);
	bool was_hot;

	if (!c)
		return;
	was_hot = c->hot;
	c->cls = cls;
	c->hot = hot;

	if (!smt_reserve || sib < 0)
		return;
	if (hot) {
		struct cpu_state *sc = cpu_state(sib);

		/* A game starts computing: background work leaves the sibling unless it is catching up on its share. */
		if (sc && sc->cls == CLS_REST && !rest_owed()) {
			stat_inc(ST_EVICT);
			scx_bpf_kick_cpu(sib, SCX_KICK_PREEMPT);
		}
	} else if (was_hot && scx_bpf_dsq_nr_queued(DSQ_OF(CLS_REST)) > 0) {
		/* The game released the core: the sibling may take background work. */
		scx_bpf_kick_cpu(sib, SCX_KICK_IDLE);
	}
}

/*
 * An idle CPU for a session or game thread: first a fully idle core (the previous one, if it is
 * idle), then any idle logical CPU.
 */
static s32 pick_idle_fg(struct task_struct *p, s32 prev_cpu)
{
	const struct cpumask *smt = scx_bpf_get_idle_smtmask();
	bool prev_core_idle = bpf_cpumask_test_cpu(prev_cpu, smt);
	s32 cpu;

	scx_bpf_put_idle_cpumask(smt);

	if (prev_core_idle && bpf_cpumask_test_cpu(prev_cpu, p->cpus_ptr) &&
	    scx_bpf_test_and_clear_cpu_idle(prev_cpu))
		return prev_cpu;
	cpu = scx_bpf_pick_idle_cpu(p->cpus_ptr, SCX_PICK_IDLE_CORE);
	if (cpu >= 0)
		return cpu;
	if (bpf_cpumask_test_cpu(prev_cpu, p->cpus_ptr) &&
	    scx_bpf_test_and_clear_cpu_idle(prev_cpu))
		return prev_cpu;
	return scx_bpf_pick_idle_cpu(p->cpus_ptr, 0);
}

s32 BPF_STRUCT_OPS(apogee_select_cpu, struct task_struct *p, s32 prev_cpu, u64 wake_flags)
{
	struct task_ctx *tc = bpf_task_storage_get(&task_ctxs, p, 0, 0);
	bool is_idle = false;
	u32 cls;
	s32 cpu;

	if (!tc)
		return prev_cpu;
	cls = task_cls(p, tc);

	if (cls != CLS_REST) {
		cpu = pick_idle_fg(p, prev_cpu);
		if (cpu < 0)
			return prev_cpu;	/* no idle CPU: enqueue will handle preemption */
	} else {
		cpu = scx_bpf_select_cpu_dfl(p, prev_cpu, wake_flags, &is_idle);
		if (!is_idle)
			return cpu;
		if (!rest_allowed(cpu)) {
			/*
			 * The CPU we found is held for a game. Its idle mark is already cleared, so wake
			 * it: it will look at the queues and go back to sleep.
			 */
			scx_bpf_kick_cpu(cpu, SCX_KICK_IDLE);
			return cpu;
		}
	}

	tc->run_cls = cls;
	task_deadline(p, tc, cls);
	stat_inc(ST_DIRECT);
	scx_bpf_dsq_insert(p, SCX_DSQ_LOCAL, task_slice(cls), 0);
	return cpu;
}

/* The thread is in the shared queue: find somebody to pick it up. */
static void wake_cpu_for(struct task_struct *p, u32 cls)
{
	u32 nr = nr_cpus(), start = scx_bpf_task_cpu(p), i;
	bool victim_main = false;
	s32 victim = -1;

	bpf_for(i, 0, nr) {
		s32 cpu = (start + i) % nr;

		if (!bpf_cpumask_test_cpu(cpu, p->cpus_ptr))
			continue;
		if (cls == CLS_REST && !rest_allowed(cpu))
			continue;
		if (scx_bpf_test_and_clear_cpu_idle(cpu)) {
			scx_bpf_kick_cpu(cpu, SCX_KICK_IDLE);
			return;
		}
	}
	if (cls == CLS_REST)
		return;

	/* No idle CPU. The session and games do not wait for a slice: preempt background work, or a game for the session. */
	bpf_for(i, 0, nr) {
		s32 cpu = (start + i) % nr;
		struct cpu_state *c = cpu_state(cpu);

		if (!c || !bpf_cpumask_test_cpu(cpu, p->cpus_ptr))
			continue;
		if (c->cls == CLS_REST) {
			victim = cpu;
			break;
		}
		if (cls == CLS_SESSION && c->cls == CLS_GAME) {
			/* The first game CPU found; with MAIN_SPARE one running the main thread gives way to any other. */
			if (victim < 0 || ((main_flags & MAIN_SPARE) && victim_main && !c->main)) {
				victim = cpu;
				victim_main = c->main;
			}
		}
	}
	if (victim_main)
		stat_inc(ST_MAIN_HIT);
	if (victim >= 0) {
		struct cpu_state *c = cpu_state(victim);

		/* So that the next thread in the same wave of wakeups picks another CPU. */
		if (c)
			c->cls = cls;
		stat_inc(ST_PREEMPT);
		scx_bpf_kick_cpu(victim, SCX_KICK_PREEMPT);
	}
}

/* The thread will find a CPU without preempting its own class: an idle one or one running a lower class. */
static bool has_idle_or_lower(struct task_struct *p, u32 cls)
{
	const struct cpumask *idle = scx_bpf_get_idle_cpumask();
	u32 nr = nr_cpus(), i;
	bool found = false;

	bpf_for(i, 0, nr) {
		struct cpu_state *c = cpu_state(i);

		if (!c || !bpf_cpumask_test_cpu(i, p->cpus_ptr))
			continue;
		if (bpf_cpumask_test_cpu(i, idle)) {
			if (cls != CLS_REST || rest_allowed(i)) {
				found = true;
				break;
			}
			continue;
		}
		if (cls != CLS_REST && (c->cls == CLS_REST || (cls == CLS_SESSION && c->cls == CLS_GAME))) {
			found = true;
			break;
		}
	}
	scx_bpf_put_idle_cpumask(idle);
	return found;
}

/*
 * A woken thread does not wait for the slice of a same-class thread if it would stand ahead of it in the
 * queue. The running thread's place is computed as if it were queued now: its virtual time with the same
 * lower bound everybody has, plus the burst length correction, plus what it has already run (its weight
 * is ignored here: for nice this only shifts the moment of preemption). The lower bound is essential: a
 * low-weight thread that keeps running on its CPU moves the class clock far ahead, and without the bound
 * everybody who got a CPU earlier would seem to stand before any woken
 * thread (measured 2026-11-29: two threads with nice 19 raised the wakeup latency from
 * 0.07 to 1.8 ms). The kernel's default scheduler does the same: the earlier deadline gets the CPU.
 * A thread no shorter than the running one lets it finish the smallest slice first. A preempted
 * thread does not count as woken, so preemptions do not chain.
 *
 * Returns the CPU of whoever is furthest ahead and marks it as taken by the woken thread, so that the
 * next one in the same wave of wakeups picks another.
 *
 * With force (the main game thread) places in the queue are not compared: the thread running longest
 * without a break is chosen. The CPU passed as skip is not considered.
 */
static s32 same_class_victim(struct task_struct *p, struct task_ctx *tc, u32 cls, bool force, s32 skip)
{
	u32 nr = nr_cpus(), start = scx_bpf_task_cpu(p), i;
	u64 now = scx_bpf_now(), burst = task_burst(tc), best = 0, floor;
	struct cpu_state *c;
	s32 victim = -1;

	if (cls >= NR_CLS)
		return -1;
	floor = vnow[cls] - slice_ns;

	bpf_for(i, 0, nr) {
		s32 cpu = (start + i) % nr;
		u64 ran, vt, pos;

		c = cpu_state(cpu);
		if (!c || c->cls != cls || cpu == skip || !bpf_cpumask_test_cpu(cpu, p->cpus_ptr))
			continue;
		if (cls == CLS_REST && !rest_allowed(cpu))
			continue;
		ran = now - c->since;
		if ((s64)ran < 0)
			continue;
		if (force) {
			if (ran >= best) {
				best = ran;
				victim = cpu;
			}
			continue;
		}
		if (ran < slice_min_ns && burst >= c->burst)
			continue;
		vt = c->vt;
		if (time_before(vt, floor))
			vt = floor;
		pos = vt + c->bonus + ran;
		if (!time_before(tc->dl, pos))
			continue;
		if (pos - tc->dl > best) {
			best = pos - tc->dl;
			victim = cpu;
		}
	}
	c = cpu_state(victim);
	if (victim < 0 || !c)
		return -1;
	c->vt = tc->vtime;
	c->bonus = tc->dl - tc->vtime;
	c->since = now;
	c->burst = burst;
	return victim;
}

void BPF_STRUCT_OPS(apogee_enqueue, struct task_struct *p, u64 enq_flags)
{
	struct task_ctx *tc = bpf_task_storage_get(&task_ctxs, p, 0, 0);
	u64 dl;
	u32 cls;

	if (!tc) {
		scx_bpf_dsq_insert(p, SCX_DSQ_GLOBAL, slice_ns, enq_flags);
		return;
	}
	cls = task_cls(p, tc);
	tc->run_cls = cls;
	dl = task_deadline(p, tc, cls);

	/*
	 * A thread pinned to one CPU does not go to the shared queue: nobody but its own CPU could
	 * take it from there, and the reservation for a game might hold it forever. Kernel threads of
	 * this kind (interrupt handling, workqueues) do not wait for somebody else's slice.
	 */
	if (p->nr_cpus_allowed == 1 || is_migration_disabled(p)) {
		stat_inc(ST_PINNED);
		scx_bpf_dsq_insert(p, SCX_DSQ_LOCAL, task_slice(cls),
				   enq_flags | ((p->flags & PF_KTHREAD) ? SCX_ENQ_PREEMPT : 0));
		return;
	}

	/* Nobody else to run on this CPU: the thread carries on unless the CPU is held for a game. */
	if (enq_flags & SCX_ENQ_LAST) {
		if (cls != CLS_REST || rest_allowed(scx_bpf_task_cpu(p))) {
			/* The main game thread, left on its CPU, gets a full slice. */
			scx_bpf_dsq_insert(p, SCX_DSQ_LOCAL, is_main(p) ? slice_ns : task_slice(cls), enq_flags);
			return;
		}
		stat_inc(ST_RESERVED);
	}

	if (cls >= NR_CLS)
		return;

	/*
	 * A woken thread that got neither an idle CPU nor one running a lower class goes straight to
	 * the CPU of a same-class thread standing behind it, past the shared queue: after the class
	 * clock jumps, the order in the queue may be stale, and somebody else would come out of it
	 * first.
	 */
	{
		/* The main game thread does not wait when it was displaced either, not only when woken. */
		bool force = (main_flags & MAIN_NOWAIT) && cls == CLS_GAME && is_main(p);
		s32 victim = -1;

		/*
		 * A thread that has just been displaced does not take its previous CPU: whoever it was
		 * displaced for is already there.
		 */
		if ((force || ((enq_flags & SCX_ENQ_WAKEUP) && (wake_preempt & (1U << cls)))) &&
		    !has_idle_or_lower(p, cls))
			victim = same_class_victim(p, tc, cls, force,
						   (enq_flags & SCX_ENQ_WAKEUP) ? -1 : scx_bpf_task_cpu(p));
		if (victim >= 0) {
			stat_inc(force ? ST_MAIN_WAKE : ST_WAKE_PREEMPT);
			scx_bpf_dsq_insert(p, SCX_DSQ_LOCAL_ON | victim, force ? slice_ns : task_slice(cls),
					   enq_flags | SCX_ENQ_PREEMPT);
			return;
		}
	}

	stat_inc(ST_ENQ_SESSION + cls);
	scx_bpf_dsq_insert_vtime(p, DSQ_OF(cls), task_slice(cls), dl, enq_flags);
	wake_cpu_for(p, cls);
}

/*
 * Accounts for time run since last_run: virtual time, burst length, load and the split between the game
 * and the rest. Called when a thread leaves the CPU and when its slice is extended
 * in place.
 */
static void account(struct task_struct *p, struct task_ctx *tc, u32 cls, u64 now)
{
	u64 delta = now - tc->last_run, weighted;

	if ((s64)delta < 0 || cls >= NR_CLS)
		return;

	tc->vtime += scale_by_task_weight_inverse(p, delta);
	tc->burst_ns += delta;
	if (main_rule())
		note_util(p, tc, delta, now);

	/*
	 * The split between the game and the rest. The class that lags goes first; so that idling does not
	 * build up debt, the lag is capped: one slice for background work (otherwise starting a build
	 * would take the CPU from a game for tens of milliseconds in a row), twenty for a game.
	 */
	if (cls == CLS_GAME) {
		weighted = delta * 100 / (game_weight ?: 100);
		__sync_fetch_and_add(&cvt[CLS_GAME], weighted);
		if (time_before(cvt[CLS_REST] + slice_ns, cvt[CLS_GAME]))
			cvt[CLS_REST] = cvt[CLS_GAME] - slice_ns;
	} else if (cls == CLS_REST) {
		__sync_fetch_and_add(&cvt[CLS_REST], delta);
		if (time_before(cvt[CLS_GAME] + 20 * slice_ns, cvt[CLS_REST]))
			cvt[CLS_GAME] = cvt[CLS_REST] - 20 * slice_ns;
	}
}

/* The thread got a CPU or a new slice on it: the class clock and what others know about this CPU. */
static void on_cpu(s32 cpu, struct task_struct *p, struct task_ctx *tc, u32 cls)
{
	struct cpu_state *c;
	u64 burst;

	if (cls >= NR_CLS)
		return;
	if (tc->vcls == cls && time_before(vnow[cls], tc->vtime))
		vnow[cls] = tc->vtime;

	/*
	 * A whole core is held only for a thread of the game itself: a session or kernel thread treated
	 * as a game for running long without sleep does not take the sibling CPU from background work.
	 */
	burst = task_burst(tc);
	set_cpu_state(cpu, cls, tc->base_cls == CLS_GAME && burst >= hot_ns);
	c = cpu_state(cpu);
	if (c) {
		c->vt = tc->vtime;
		c->bonus = tc->dl - tc->vtime;
		c->since = tc->last_run;
		c->burst = burst;
		c->main = is_main(p);
	}
}

/*
 * A thread whose slice has ended carries on on its CPU: the slice is extended in place.
 * This used to go through SCX_OPS_ENQ_LAST: the kernel first switched the CPU to idle, put the thread
 * into the local queue and brought it straight back. Measured 2026-11-30: a lone busy thread lost the
 * CPU 504 times a second that way, against 13 with scx_bpfland; the Minecraft render thread in flight
 * 435-540 times, against 100 with the kernel's default scheduler.
 * Everything done at a slice boundary is done here too: accounting, class, place in the queue, CPU
 * state. Returns false if the thread cannot carry on in place (its class has changed): it then takes
 * the usual path through enqueue.
 */
static bool keep_running(s32 cpu, struct task_struct *prev, struct task_ctx *tc)
{
	u32 cls = tc->run_cls;
	u64 now;

	if (cls >= NR_CLS || !tc->last_run)
		return false;
	now = scx_bpf_now();
	account(prev, tc, cls, now);
	tc->last_run = now;
	if (task_cls(prev, tc) != cls)
		return false;
	task_deadline(prev, tc, cls);
	on_cpu(cpu, prev, tc, cls);
	/* The main game thread gets a full slice, the others share it with the queue of their class. */
	scx_bpf_task_set_slice(prev, is_main(prev) ? slice_ns : task_slice(cls));
	stat_inc(ST_KEEP);
	return true;
}

void BPF_STRUCT_OPS(apogee_dispatch, s32 cpu, struct task_struct *prev)
{
	struct task_ctx *ptc = NULL;
	u32 prev_cls = CLS_NONE;

	/* The thread whose slice has just ended but which is ready to go on. */
	if (prev && (prev->scx.flags & SCX_TASK_QUEUED)) {
		ptc = bpf_task_storage_get(&task_ctxs, prev, 0, 0);
		if (ptc)
			prev_cls = ptc->run_cls;
	}

	if (scx_bpf_dsq_move_to_local(DSQ_OF(CLS_SESSION), 0))
		return;
	if (prev_cls == CLS_SESSION) {
		keep_running(cpu, prev, ptc);
		return;
	}

	/*
	 * Background work lags behind its share: it goes ahead of the game, onto a held CPU too. With
	 * MAIN_SPARE it does not take the share on the main game thread's CPU: any other CPU where a slice
	 * ends or a thread falls asleep will provide it (in Minecraft flight, thousands of times a second).
	 */
	if (rest_owed() &&
	    !((main_flags & MAIN_SPARE) && prev && prev_cls == CLS_GAME && is_main(prev)) &&
	    (prev_cls == CLS_GAME || is_reserved(cpu) || scx_bpf_dsq_nr_queued(DSQ_OF(CLS_GAME)) > 0) &&
	    scx_bpf_dsq_move_to_local(DSQ_OF(CLS_REST), 0)) {
		stat_inc(ST_OWED);
		return;
	}
	/* The main game thread does not give its CPU to the queue of its own game: other CPUs pick them up. */
	if ((main_flags & MAIN_NOWAIT) && prev && ptc && prev_cls == CLS_GAME && is_main(prev)) {
		bool waiters = scx_bpf_dsq_nr_queued(DSQ_OF(CLS_GAME)) > 0;

		if (keep_running(cpu, prev, ptc)) {
			if (waiters)
				stat_inc(ST_MAIN_KEEP);
			return;
		}
	}
	/*
	 * A queued game thread goes before one that has used up its slice. If the game queue is empty, the
	 * game thread carries on: background work that is owed nothing does not replace it.
	 */
	if (scx_bpf_dsq_move_to_local(DSQ_OF(CLS_GAME), 0))
		return;
	if (prev_cls == CLS_GAME) {
		keep_running(cpu, prev, ptc);
		return;
	}
	if (is_reserved(cpu)) {
		if (scx_bpf_dsq_nr_queued(DSQ_OF(CLS_REST)) > 0)
			stat_inc(ST_RESERVED);
		return;
	}
	/* Background work carries on only if its queue is empty; otherwise it joins it through enqueue. */
	if (!scx_bpf_dsq_move_to_local(DSQ_OF(CLS_REST), 0) && prev_cls == CLS_REST)
		keep_running(cpu, prev, ptc);
}

void BPF_STRUCT_OPS(apogee_running, struct task_struct *p)
{
	struct task_ctx *tc = bpf_task_storage_get(&task_ctxs, p, 0, 0);
	s32 cpu = scx_bpf_task_cpu(p);
	u32 cls;

	if (!tc)
		return;
	cls = tc->run_cls;
	if (cls >= NR_CLS)
		return;
	tc->last_run = scx_bpf_now();
	on_cpu(cpu, p, tc, cls);
}

void BPF_STRUCT_OPS(apogee_stopping, struct task_struct *p, bool runnable)
{
	struct task_ctx *tc = bpf_task_storage_get(&task_ctxs, p, 0, 0);

	if (!tc || !tc->last_run)
		return;
	account(p, tc, tc->run_cls, scx_bpf_now());
	tc->last_run = 0;
}

void BPF_STRUCT_OPS(apogee_quiescent, struct task_struct *p, u64 deq_flags)
{
	struct task_ctx *tc;

	if (!(deq_flags & SCX_DEQ_SLEEP))
		return;
	tc = bpf_task_storage_get(&task_ctxs, p, 0, 0);
	if (!tc)
		return;
	tc->burst_ema = (tc->burst_ema * 3 + tc->burst_ns) / 4;
	tc->burst_ns = 0;
}

void BPF_STRUCT_OPS(apogee_update_idle, s32 cpu, bool idle)
{
	if (idle)
		set_cpu_state(cpu, CLS_NONE, false);
}

s32 BPF_STRUCT_OPS(apogee_init_task, struct task_struct *p, struct scx_init_task_args *args)
{
	struct task_ctx *tc = bpf_task_storage_get(&task_ctxs, p, 0, BPF_LOCAL_STORAGE_GET_F_CREATE);

	if (!tc)
		return -ENOMEM;
	tc->vcls = CLS_NONE;
	tc->run_cls = CLS_REST;
	return 0;
}

s32 BPF_STRUCT_OPS_SLEEPABLE(apogee_init)
{
	int cls, ret;

	bpf_for(cls, 0, NR_CLS) {
		ret = scx_bpf_create_dsq(DSQ_OF(cls), -1);
		if (ret) {
			scx_bpf_error("failed to create the queue of class %d (%d)", cls, ret);
			return ret;
		}
	}
	return 0;
}

void BPF_STRUCT_OPS(apogee_exit, struct scx_exit_info *ei)
{
	UEI_RECORD(uei, ei);
}

SCX_OPS_DEFINE(apogee_ops,
	       .select_cpu		= (void *)apogee_select_cpu,
	       .enqueue			= (void *)apogee_enqueue,
	       .dispatch		= (void *)apogee_dispatch,
	       .running			= (void *)apogee_running,
	       .stopping		= (void *)apogee_stopping,
	       .quiescent		= (void *)apogee_quiescent,
	       .update_idle		= (void *)apogee_update_idle,
	       .init_task		= (void *)apogee_init_task,
	       .init			= (void *)apogee_init,
	       .exit			= (void *)apogee_exit,
	       .flags			= SCX_OPS_ENQ_LAST | SCX_OPS_KEEP_BUILTIN_IDLE,
	       .timeout_ms		= 5000,
	       .name			= "apogee");
