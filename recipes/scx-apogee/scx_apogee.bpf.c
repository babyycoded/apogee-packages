/* SPDX-License-Identifier: GPL-2.0 */
/*
 * scx_apogee: планировщик процессора Apogee на sched_ext.
 *
 * Готовые планировщики угадывают, какой поток важен, по его поведению. Apogee это знает точно:
 * игра лежит в группе game.slice (её туда кладут game-scope.conf и служба game-bridge пакета
 * apogee-tune), композитор, звук и оболочка лежат в session.slice. Планировщик берёт класс потока
 * из его группы и делает три вещи, которых нет у планировщиков общего назначения:
 *
 *   1. Три класса. «Стол» (session.slice и потоки ядра) идёт первым, но только пока поток работает
 *      коротко: после session_budget_ns без сна он считается как игра. «Игра» и «остальное» делят
 *      процессор по весам (по умолчанию 10:1), когда его не хватает; лишнее достаётся тому, кому нужно.
 *   2. Поток игры не ждёт конца чужого кванта: если свободных процессоров нет, он вытесняет фон сразу.
 *   3. Целое ядро горячему потоку игры. Два потока на одном физическом ядре (SMT) делят его
 *      исполнительные блоки. Пока поток игры считает, фон на соседний логический процессор не
 *      ставится, кроме доли, положенной ему по весу.
 *
 * Внутри класса порядок по виртуальному времени с поправкой на длину рабочего отрезка: кто работает
 * коротко, тот раньше в очереди. Проснувшийся поток стола или обычной программы не ждёт конца
 * кванта потока своего класса, который в этой очереди стоял бы позже него (замер 2026-11-29: без
 * этого обычная программа под фоновой компиляцией просыпалась за 0,2–0,66 мс против 0,06 мс у
 * штатного планировщика).
 *
 * Загрузчик: scx_apogee.c. Он же сообщает номера групп (они меняются, когда slice создаётся заново).
 */
#include <scx/common.bpf.h>

char _license[] SEC("license") = "GPL";

UEI_DEFINE(uei);

enum apogee_cls {
	CLS_SESSION,
	CLS_GAME,
	CLS_REST,
	NR_CLS,
	CLS_NONE = NR_CLS,	/* процессор простаивает */
};

#define DSQ_OF(cls)	(0x100 + (cls))
#define MAX_CPUS	256
#define MAX_CGIDS	8

enum apogee_stat {
	ST_DIRECT,		/* разбуженный поток сразу получил свободный процессор */
	ST_ENQ_SESSION,
	ST_ENQ_GAME,
	ST_ENQ_REST,
	ST_PINNED,		/* поток привязан к одному процессору: мимо общих очередей */
	ST_PREEMPT,		/* фон вытеснен ради стола или игры */
	ST_EVICT,		/* фон снят с соседа горячего потока игры */
	ST_RESERVED,		/* процессор оставлен пустым: сосед занят игрой */
	ST_OWED,		/* фон получил процессор вперёд игры по своей доле */
	ST_DEMOTED,		/* поток стола исчерпал короткий отрезок и посчитан как игра */
	ST_WAKE_PREEMPT,	/* проснувшийся поток вытеснил поток своего класса, стоявший бы в очереди позже */
	ST_MAIN_KEEP,		/* главный поток игры остался на процессоре, хотя в очереди игры ждали */
	ST_MAIN_WAKE,		/* главный поток игры, проснувшись или потеряв процессор, занял процессор другого потока игры */
	ST_MAIN_HIT,		/* стол вытеснил главный поток игры: других потоков игры на процессорах не было */
	ST_KEEP,		/* квант потока продлён на месте: больше на этом процессоре запускать некого */
	ST_NR,
};

/* Настройки, загрузчик задаёт их до загрузки. */
const volatile u64 slice_ns = 1000000;		/* квант */
const volatile u64 slice_min_ns = 250000;	/* наименьший квант при длинной очереди */
const volatile u64 session_budget_ns = 4000000;	/* сколько поток стола работает без сна, оставаясь первым */
const volatile u64 hot_ns = 200000;		/* с какого рабочего отрезка поток игры считается горячим */
const volatile u32 game_weight = 1000;		/* вес класса игры против 100 у остального */
const volatile bool smt_reserve = true;
/*
 * Вытеснение при пробуждении внутри класса, бит на класс. По умолчанию стол и остальные программы.
 * Внутри класса игры оно выключено: замер 2026-11-29 показал, что потоки игры, вытесняя друг друга,
 * теряют больше, чем находят (Cyberpunk под нагрузкой 93,9 кадра против 94,7; Minecraft в полёте
 * 1 % low 230 против 251).
 */
const volatile u32 wake_preempt = (1U << CLS_SESSION) | (1U << CLS_REST);
/*
 * Главный поток игры: самый занятый её поток, от которого зависит время кадра (в Minecraft поток
 * отрисовки). Что ему положено, задаёт маска main_flags (флаг -M), 0 выключает всё:
 *   MAIN_SPARE  поток рабочего стола или ядра, которому нужен процессор игры, занимает процессор
 *               другого её потока, а главного трогает, только если других нет; фон, которому
 *               положена доля, тоже берёт её не на процессоре главного потока. Замер 2026-11-29
 *               (Minecraft «полёт», серии M и N): стол вытесняет игру около 1100 раз в секунду,
 *               без правила каждое десятое вытеснение попадает по главному потоку, с правилом 2 в секунду;
 *   MAIN_NOWAIT главный поток не ждёт за рабочими потоками своей игры. Когда его квант кончился, а
 *               в очереди игры кто-то стоит, он продолжает: ожидающих разбирают остальные процессоры.
 *               Проснувшись или потеряв процессор при занятых процессорах, он сразу занимает
 *               процессор того потока своей игры, который работает дольше всех. Общее вытеснение
 *               внутри класса игры (-G) замером отвергнуто: там рабочие потоки вытесняют друг друга.
 *               Здесь вытесняет только один поток.
 */
#define MAIN_SPARE	(1U << 0)
#define MAIN_NOWAIT	(1U << 1)
#define MAIN_COUNT	(1U << 2)	/* только находить главный поток и считать, сколько раз его вытеснил стол */
/*
 * Проверено и убрано (серия Q, 2026-11-30): будить главный поток на прежнем процессоре, даже когда
 * соседний логический процессор занят. Ожидание процессора у потока отрисовки то же (2,5 % против 2,6 %),
 * 1 % low тот же (247 против 247).
 */
const volatile u32 main_flags = 0;
const volatile u32 slice_level = 4;		/* глубина game.slice и session.slice в дереве групп */
const volatile s32 sibling[MAX_CPUS];		/* сосед по физическому ядру, -1 если его нет */

/* Номера групп, загрузчик обновляет их на ходу и увеличивает cgid_gen. */
u64 game_cgids[MAX_CGIDS];
u64 session_cgids[MAX_CGIDS];
u32 cgid_gen;

u64 stats[ST_NR];

struct cpu_state {
	u32 cls;	/* класс потока, который сейчас на процессоре */
	u32 hot;	/* на процессоре горячий поток игры */
	u64 vt;		/* виртуальное время потока в момент, когда он получил процессор */
	u64 bonus;	/* его поправка на длину рабочего отрезка: место в очереди равно vt + bonus */
	u64 since;	/* когда получил процессор */
	u64 burst;	/* обычная длина его рабочего отрезка */
	u32 main;	/* на процессоре главный поток игры */
};
static struct cpu_state cpus[MAX_CPUS];

static u64 vnow[NR_CLS];	/* часы виртуального времени каждого класса */
static u64 cvt[NR_CLS];		/* потреблённое классом время с учётом веса класса: делёж игра/остальное */

struct task_ctx {
	u64 cg;		/* группа, для которой посчитан base_cls */
	u32 gen;
	u32 base_cls;	/* класс по группе */
	u32 run_cls;	/* класс, с которым поток поставлен в очередь */
	u32 vcls;	/* по часам какого класса идёт vtime */
	u64 vtime;
	u64 dl;		/* место в очереди класса: vtime плюс поправка на длину рабочего отрезка */
	u64 last_run;
	u64 burst_ns;	/* сколько поток отработал с последнего сна */
	u64 burst_ema;	/* обычная длина такого отрезка */
	u64 win_start;	/* начало окна, за которое считается загрузка потока */
	u64 win_run;	/* сколько он отработал в этом окне */
	u32 util;	/* загрузка за прошлое окно, 1024 = процессор целиком */
};

/* Главный поток игры: кто он, его загрузка и когда она последний раз считалась. */
#define MAIN_WIN_NS	(50ULL * 1000 * 1000)	/* окно счёта загрузки */
#define MAIN_STALE_NS	(250ULL * 1000 * 1000)	/* главный, о котором столько не слышно, уступает место любому */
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
 * barrier_var не даёт компилятору выбросить проверку границ: он сам выводит, что номер процессора
 * меньше MAX_CPUS, а проверяющему ядра этого вывода не видно.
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

/* Фону положена его доля: его взвешенное потребление отстаёт от игры. */
static bool rest_owed(void)
{
	return time_before(cvt[CLS_REST], cvt[CLS_GAME]);
}

/* Процессор придержан для игры: на соседнем логическом процессоре того же ядра считает её поток. */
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

/* Класс потока для ближайшей постановки в очередь. */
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
 * Загрузка потока за окно и выбор главного потока игры: им становится поток, занятый заметно больше
 * нынешнего главного (на восьмую часть), или любой поток игры, если главный пропал.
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

/* Обычная длина рабочего отрезка потока; у потока, который работает дольше обычного, текущая. */
static u64 task_burst(struct task_ctx *tc)
{
	return tc->burst_ema > tc->burst_ns ? tc->burst_ema : tc->burst_ns;
}

/*
 * Место потока в очереди класса. Считается при каждой постановке, в том числе когда поток идёт на
 * процессор мимо общей очереди: по этому числу его потом сравнивают с проснувшимися.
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
	/* Спавший поток не копит фору больше одного кванта. */
	vtime = tc->vtime;
	if (time_before(vtime, vnow[cls] - slice_ns))
		vtime = vnow[cls] - slice_ns;
	tc->vtime = vtime;

	/* Кто обычно работает коротко, встаёт раньше; поправка ограничена, очередь никого не теряет. */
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

		/* Игра начала считать: фон уходит с соседа, если только не добирает свою долю. */
		if (sc && sc->cls == CLS_REST && !rest_owed()) {
			stat_inc(ST_EVICT);
			scx_bpf_kick_cpu(sib, SCX_KICK_PREEMPT);
		}
	} else if (was_hot && scx_bpf_dsq_nr_queued(DSQ_OF(CLS_REST)) > 0) {
		/* Игра освободила ядро: сосед может взять фон. */
		scx_bpf_kick_cpu(sib, SCX_KICK_IDLE);
	}
}

/*
 * Свободный процессор для потока стола или игры: сначала целиком свободное ядро (прежнее, если
 * оно такое), потом любой свободный логический процессор.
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
			return prev_cpu;	/* свободных нет: вытеснением займётся enqueue */
	} else {
		cpu = scx_bpf_select_cpu_dfl(p, prev_cpu, wake_flags, &is_idle);
		if (!is_idle)
			return cpu;
		if (!rest_allowed(cpu)) {
			/*
			 * Найденный процессор придержан для игры. Отметка «свободен» с него уже
			 * снята, поэтому будим его: он заглянет в очереди и уснёт обратно.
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

/* Поток поставлен в общую очередь: находим, кто его возьмёт. */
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

	/* Свободных нет. Стол и игра не ждут конца чужого кванта: вытесняем фон, для стола годится и игра. */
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
			/* Первый попавшийся процессор игры; с MAIN_SPARE занятый главным потоком уступает любому другому. */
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

		/* Чтобы следующий поток в той же волне пробуждений выбрал другой процессор. */
		if (c)
			c->cls = cls;
		stat_inc(ST_PREEMPT);
		scx_bpf_kick_cpu(victim, SCX_KICK_PREEMPT);
	}
}

/* Потоку найдётся процессор без вытеснения своего класса: есть свободный или занятый классом ниже. */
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
 * Проснувшийся поток не ждёт конца кванта потока своего класса, если в очереди стоял бы раньше него.
 * Место работающего потока считается так, как если бы его поставили в очередь сейчас: его виртуальное
 * время с той же нижней границей, что у всех, плюс поправка на длину отрезка, плюс то, что он уже
 * отработал (вес потока тут не учитывается: для nice это сдвигает только момент вытеснения). Нижняя
 * граница нужна обязательно: поток с низким весом, продолжая работать на своём процессоре, переводит
 * часы класса далеко вперёд, и без неё все, кто получил процессор до этого, казались бы стоящими
 * раньше любого проснувшегося (замер 2026-11-29: два потока с nice 19 поднимали задержку пробуждения
 * с 0,07 до 1,8 мс). Так же поступает штатный планировщик: у кого срок раньше, тот и на процессоре.
 * Потоку, который не короче работающего, тот сначала дорабатывает наименьший квант. Вытесненный
 * поток проснувшимся не считается, поэтому цепочки вытеснений не возникает.
 *
 * Возвращает процессор того, кто ушёл дальше всех, и помечает его занятым проснувшимся потоком,
 * чтобы следующий в той же волне пробуждений выбрал другой.
 *
 * С force (главный поток игры) место в очереди не сравнивается: выбирается поток, работающий без
 * перерыва дольше всех. Процессор skip не рассматривается.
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
	 * Привязанный к одному процессору поток в общую очередь не идёт: там его не возьмёт никто,
	 * кроме его процессора, а резерв под игру мог бы держать его бесконечно. Потоки ядра такого
	 * рода (обработка прерываний, очереди работ) не ждут конца чужого кванта.
	 */
	if (p->nr_cpus_allowed == 1 || is_migration_disabled(p)) {
		stat_inc(ST_PINNED);
		scx_bpf_dsq_insert(p, SCX_DSQ_LOCAL, task_slice(cls),
				   enq_flags | ((p->flags & PF_KTHREAD) ? SCX_ENQ_PREEMPT : 0));
		return;
	}

	/* Больше на этом процессоре запускать некого: поток продолжает, если процессор не придержан. */
	if (enq_flags & SCX_ENQ_LAST) {
		if (cls != CLS_REST || rest_allowed(scx_bpf_task_cpu(p))) {
			/* Главный поток игры, оставленный на процессоре, получает квант целиком. */
			scx_bpf_dsq_insert(p, SCX_DSQ_LOCAL, is_main(p) ? slice_ns : task_slice(cls), enq_flags);
			return;
		}
		stat_inc(ST_RESERVED);
	}

	if (cls >= NR_CLS)
		return;

	/*
	 * Проснувшийся поток, которому не досталось ни свободного процессора, ни процессора классом
	 * ниже, идёт прямо на процессор потока своего класса, стоящего в очереди позже него, мимо общей
	 * очереди: порядок в ней после скачка часов класса бывает устаревшим, и первым из неё вышел бы
	 * не он.
	 */
	{
		/* Главный поток игры не ждёт и тогда, когда его самого сняли с процессора (не только проснувшись). */
		bool force = (main_flags & MAIN_NOWAIT) && cls == CLS_GAME && is_main(p);
		s32 victim = -1;

		/*
		 * Поток, которого только что сняли, свой прежний процессор не занимает: там уже тот, ради
		 * кого его сняли.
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
 * Учёт отработанного с отметки last_run: виртуальное время потока, длина рабочего отрезка, загрузка,
 * делёж между игрой и остальным. Вызывается, когда поток уходит с процессора и когда его квант
 * продлевается на месте.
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
	 * Делёж между игрой и остальным. Отставший класс идёт первым; чтобы простой не копился
	 * в долг, отставание ограничено: фону одним квантом (иначе запуск сборки отнимал бы у игры
	 * процессор на десятки миллисекунд подряд), игре двадцатью.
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

/* Поток получил процессор или новый квант на нём: часы класса и то, что о процессоре знают остальные. */
static void on_cpu(s32 cpu, struct task_struct *p, struct task_ctx *tc, u32 cls)
{
	struct cpu_state *c;
	u64 burst;

	if (cls >= NR_CLS)
		return;
	if (tc->vcls == cls && time_before(vnow[cls], tc->vtime))
		vnow[cls] = tc->vtime;

	/*
	 * Целое ядро придерживается только под поток самой игры: поток стола или ядра, посчитанный
	 * как игра за долгую работу без сна, соседний процессор у фона не отнимает.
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
 * Поток, чей квант кончился, продолжает на своём процессоре: квант продлевается на месте.
 * Раньше продление шло через SCX_OPS_ENQ_LAST: ядро сначала переключало процессор на «простой»,
 * ставило поток в местную очередь и тут же возвращало его. Замер 2026-11-30: одинокий занятый поток
 * так терял процессор 504 раза в секунду против 13 у scx_bpfland, поток отрисовки Minecraft в «полёте»
 * 435–540 раз против 100 у штатного планировщика.
 * Всё, что делалось на границе кванта, делается и здесь: учёт отработанного, класс, место в очереди,
 * состояние процессора. Возвращает false, если продолжать на месте нельзя (у потока сменился класс):
 * тогда он идёт обычной дорогой через enqueue.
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
	/* Главный поток игры получает квант целиком, остальные делят его с очередью своего класса. */
	scx_bpf_task_set_slice(prev, is_main(prev) ? slice_ns : task_slice(cls));
	stat_inc(ST_KEEP);
	return true;
}

void BPF_STRUCT_OPS(apogee_dispatch, s32 cpu, struct task_struct *prev)
{
	struct task_ctx *ptc = NULL;
	u32 prev_cls = CLS_NONE;

	/* Поток, чей квант только что кончился, но который готов считать дальше. */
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
	 * Фон отстал от своей доли: он идёт вперёд игры и на придержанный процессор тоже. С MAIN_SPARE
	 * долю он берёт не на процессоре главного потока игры: её отдаст любой другой процессор, на
	 * котором кончится квант или уснёт поток (в «полёте» Minecraft это тысячи раз в секунду).
	 */
	if (rest_owed() &&
	    !((main_flags & MAIN_SPARE) && prev && prev_cls == CLS_GAME && is_main(prev)) &&
	    (prev_cls == CLS_GAME || is_reserved(cpu) || scx_bpf_dsq_nr_queued(DSQ_OF(CLS_GAME)) > 0) &&
	    scx_bpf_dsq_move_to_local(DSQ_OF(CLS_REST), 0)) {
		stat_inc(ST_OWED);
		return;
	}
	/* Главный поток игры не уступает процессор очереди своей игры: ожидающих разбирают остальные процессоры. */
	if ((main_flags & MAIN_NOWAIT) && prev && ptc && prev_cls == CLS_GAME && is_main(prev)) {
		bool waiters = scx_bpf_dsq_nr_queued(DSQ_OF(CLS_GAME)) > 0;

		if (keep_running(cpu, prev, ptc)) {
			if (waiters)
				stat_inc(ST_MAIN_KEEP);
			return;
		}
	}
	/*
	 * Игра в очереди идёт раньше игры, отработавшей квант. Если очередь игры пуста, поток игры
	 * продолжает: фон, которому ничего не положено, его не сменяет.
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
	/* Фон продолжает, только если в его очереди никого: иначе он встаёт в неё через enqueue. */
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
			scx_bpf_error("очередь класса %d не создана (%d)", cls, ret);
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
