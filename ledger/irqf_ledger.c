/* irqf_ledger.c - see irqf_ledger.h */
#include <string.h>
#include "irqf_ledger.h"

/* Audit L-a: cost * 1e6 overflowed uint64_t for cost > ~1.8e13 ns, which
 * wrapped to a SMALL utilisation and could over-admit. Durations above
 * IRQF_LEDGER_MAX_NS are now treated as a full CPU (fail safe); below it the
 * products fit easily (1e10 * 1e6 = 1e16 < 1.8e19). */
static uint32_t util_ppm(uint64_t cost, uint64_t tau)
{
    if (tau == 0u || cost >= tau || cost > IRQF_LEDGER_MAX_NS || tau > IRQF_LEDGER_MAX_NS) {
        return 1000000u;   /* out of range or >= 100 %: a full CPU, never admitted under a cap < 100 % */
    }
    /* round up: admission must never under-estimate load */
    uint64_t u = (cost * 1000000u + tau - 1u) / tau;
    return (u > 1000000u) ? 1000000u : (uint32_t)u;
}

/* Smallest tau with util_ppm(cost, tau) <= target_ppm (cost <= MAX_NS here). */
static uint64_t tau_for(uint64_t cost, uint32_t target_ppm)
{
    if (target_ppm == 0u || cost > IRQF_LEDGER_MAX_NS) {
        return UINT64_MAX;
    }
    return (cost * 1000000u + target_ppm - 1u) / target_ppm;
}

/* Audit L-g: ids are never 0 (0 means "refused") and never one in use, even
 * after next_id wraps. */
static uint32_t alloc_id(irqf_ledger_t *l)
{
    for (;;) {
        uint32_t id = l->next_id++;
        if (id == 0u) {
            continue;
        }
        if (irqf_ledger_get(l, id) == 0) {
            return id;
        }
    }
}

void irqf_ledger_init(irqf_ledger_t *l, uint32_t ncpu, uint32_t cap_ppm)
{
    memset(l, 0, sizeof *l);
    l->ncpu = (ncpu > IRQF_LEDGER_MAX_CPUS) ? IRQF_LEDGER_MAX_CPUS : ncpu;
    for (uint32_t i = 0u; i < l->ncpu; i++) {
        l->cap_ppm[i] = cap_ppm;
    }
    l->next_id = 1u;
}

uint32_t irqf_ledger_util_ppm(const irqf_ledger_t *l, uint32_t cpu)
{
    uint32_t sum = 0u;
    for (int i = 0; i < IRQF_LEDGER_MAX_ENTRIES; i++) {
        if (l->e[i].used && l->e[i].cpu == cpu) {
            sum += util_ppm(l->e[i].cost_ns, l->e[i].tau_ns);
        }
    }
    return sum;
}

/* Try to free `need` ppm on cpu by stretching entries of class cls.
 * Works on the scratch copy; returns ppm freed. */
static uint32_t stretch(irqf_ledger_t *s, uint32_t cpu, irqf_class_t cls, uint32_t need)
{
    uint32_t freed = 0u;
    for (int i = 0; i < IRQF_LEDGER_MAX_ENTRIES && freed < need; i++) {
        irqf_ledger_entry_t *e = &s->e[i];
        if (!e->used || e->cpu != cpu || e->cls != cls || e->tau_ns >= e->tau_max_ns) {
            continue;
        }
        uint32_t now_u = util_ppm(e->cost_ns, e->tau_ns);
        uint32_t min_u = util_ppm(e->cost_ns, e->tau_max_ns);
        uint32_t want = need - freed;
        uint32_t target = (now_u - min_u > want) ? now_u - want : min_u;
        uint64_t t = tau_for(e->cost_ns, target);
        if (t > e->tau_max_ns) {
            t = e->tau_max_ns;
        }
        if (t < e->tau_ns) {
            t = e->tau_ns;
        }
        uint32_t new_u = util_ppm(e->cost_ns, t);
        e->tau_ns = t;
        freed += now_u - new_u;
    }
    return freed;
}

uint32_t irqf_ledger_admit(irqf_ledger_t *l, uint32_t cpu, irqf_class_t cls,
                           uint64_t cost_ns, uint64_t tau_ns, uint64_t tau_max_ns)
{
    if (cpu >= l->ncpu || tau_ns == 0u || tau_max_ns < tau_ns) {
        return 0u;
    }
    int slot = -1;
    for (int i = 0; i < IRQF_LEDGER_MAX_ENTRIES; i++) {
        if (!l->e[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        return 0u;
    }

    irqf_ledger_t s = *l;  /* all-or-nothing: work on a copy */
    uint32_t cap = s.cap_ppm[cpu];
    uint32_t total = irqf_ledger_util_ppm(&s, cpu) + util_ppm(cost_ns, tau_ns);

    if (total > cap) {
        (void)stretch(&s, cpu, IRQF_CLASS_C, total - cap);
        total = irqf_ledger_util_ppm(&s, cpu) + util_ppm(cost_ns, tau_ns);
        if (total > cap) {
            (void)stretch(&s, cpu, IRQF_CLASS_B, total - cap);
            total = irqf_ledger_util_ppm(&s, cpu) + util_ppm(cost_ns, tau_ns);
        }
        if (total > cap) {
            return 0u;  /* class A is never stretched */
        }
    }

    irqf_ledger_entry_t *e = &s.e[slot];
    e->used = true;
    e->id = alloc_id(&s);
    e->cpu = cpu;
    e->cls = cls;
    e->cost_ns = cost_ns;
    e->tau_ns = tau_ns;
    e->tau_min_ns = tau_ns;
    e->tau_max_ns = tau_max_ns;
    e->owner_pid = 0;
    e->orphan = false;
    s.gen++;
    *l = s;
    return e->id;
}

bool irqf_ledger_release(irqf_ledger_t *l, uint32_t id)
{
    uint32_t cpu = 0u;
    bool found = false;
    for (int i = 0; i < IRQF_LEDGER_MAX_ENTRIES; i++) {
        if (l->e[i].used && l->e[i].id == id) {
            cpu = l->e[i].cpu;
            memset(&l->e[i], 0, sizeof l->e[i]);
            found = true;
            l->gen++;
            break;
        }
    }
    if (!found) {
        return false;
    }
    /* relax stretched entries, class A/B first so the more critical recover first */
    for (int cls = IRQF_CLASS_A; cls <= IRQF_CLASS_C; cls++) {
        for (int i = 0; i < IRQF_LEDGER_MAX_ENTRIES; i++) {
            irqf_ledger_entry_t *e = &l->e[i];
            if (!e->used || e->cpu != cpu || (int)e->cls != cls || e->tau_ns <= e->tau_min_ns) {
                continue;
            }
            uint32_t total = irqf_ledger_util_ppm(l, cpu);
            uint32_t cur = util_ppm(e->cost_ns, e->tau_ns);
            uint32_t room = (l->cap_ppm[cpu] > total) ? l->cap_ppm[cpu] - total : 0u;
            uint64_t t = tau_for(e->cost_ns, cur + room);
            if (t < e->tau_min_ns) {
                t = e->tau_min_ns;
            }
            if (t < e->tau_ns) {
                e->tau_ns = t;
            }
        }
    }
    return true;
}

const irqf_ledger_entry_t *irqf_ledger_get(const irqf_ledger_t *l, uint32_t id)
{
    for (int i = 0; i < IRQF_LEDGER_MAX_ENTRIES; i++) {
        if (l->e[i].used && l->e[i].id == id) {
            return &l->e[i];
        }
    }
    return 0;
}

bool irqf_ledger_set_owner(irqf_ledger_t *l, uint32_t id, int32_t pid, bool orphan)
{
    for (int i = 0; i < IRQF_LEDGER_MAX_ENTRIES; i++) {
        if (l->e[i].used && l->e[i].id == id) {
            if (l->e[i].owner_pid != pid || l->e[i].orphan != orphan) {
                l->e[i].owner_pid = pid;
                l->e[i].orphan = orphan;
                l->gen++;
            }
            return true;
        }
    }
    return false;
}

uint32_t irqf_ledger_find_orphan(const irqf_ledger_t *l, int32_t pid, uint32_t cpu,
                                 irqf_class_t cls, uint64_t cost_ns, uint64_t tau_min_ns,
                                 uint64_t tau_max_ns)
{
    if (pid <= 0) {
        return 0u;
    }
    for (int i = 0; i < IRQF_LEDGER_MAX_ENTRIES; i++) {
        const irqf_ledger_entry_t *e = &l->e[i];
        if (e->used && e->orphan && e->owner_pid == pid && e->cpu == cpu && e->cls == cls &&
            e->cost_ns == cost_ns && e->tau_min_ns == tau_min_ns && e->tau_max_ns == tau_max_ns) {
            return e->id;
        }
    }
    return 0u;
}
