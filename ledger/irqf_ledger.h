/*
 * irqf_ledger.h - per-CPU interrupt-load admission (invariant I2, theorem T3).
 *
 * Each fenced line declares, per CPU, a worst-case cost per pass c (+ overhead
 * c_o) and a token period tau. Its utilisation is (c + c_o) / tau. A CPU's
 * total must stay <= its cap. When a new line does not fit, tau of class C
 * entries is lengthened first, then class B, never class A, each no further
 * than its own tau_max. If it still does not fit, the request is refused and
 * nothing changes.
 *
 * Pure arithmetic in parts-per-million. The QNX resource manager that wraps
 * it is qnx/irqf_ledgerd.c (/dev/irqf/ledger, protocol in irqf_ledger_proto.h).
 */
#ifndef IRQF_LEDGER_H
#define IRQF_LEDGER_H

#include <stdbool.h>
#include <stdint.h>

#define IRQF_LEDGER_MAX_CPUS    8
#define IRQF_LEDGER_MAX_ENTRIES 32
/* Largest cost or period the arithmetic handles exactly (10 s). Larger values
 * are refused by the protocol and treated as a full CPU by the arithmetic. */
#define IRQF_LEDGER_MAX_NS      10000000000ull

typedef enum { IRQF_CLASS_A = 0, IRQF_CLASS_B = 1, IRQF_CLASS_C = 2 } irqf_class_t;

typedef struct {
    bool         used;
    uint32_t     id;
    uint32_t     cpu;
    irqf_class_t cls;
    uint64_t     cost_ns;    /* c + c_o */
    uint64_t     tau_ns;     /* current, may be stretched */
    uint64_t     tau_min_ns; /* requested */
    uint64_t     tau_max_ns; /* longest the owner accepts */
    /* RC2 persistence (ledger arithmetic ignores these): */
    int32_t      owner_pid;  /* process that admitted it (0 = unknown) */
    bool         orphan;     /* restored from disk, not yet re-claimed by its owner */
} irqf_ledger_entry_t;

typedef struct {
    uint32_t cap_ppm[IRQF_LEDGER_MAX_CPUS]; /* e.g. 200000 = 20 % */
    uint32_t ncpu;
    uint32_t next_id;
    uint32_t gen;            /* incremented on every change (persistence trigger) */
    irqf_ledger_entry_t e[IRQF_LEDGER_MAX_ENTRIES];
} irqf_ledger_t;

void     irqf_ledger_init(irqf_ledger_t *l, uint32_t ncpu, uint32_t cap_ppm);
uint32_t irqf_ledger_util_ppm(const irqf_ledger_t *l, uint32_t cpu);

/* Returns an id > 0 on success, 0 if refused (nothing changed). */
uint32_t irqf_ledger_admit(irqf_ledger_t *l, uint32_t cpu, irqf_class_t cls,
                           uint64_t cost_ns, uint64_t tau_ns, uint64_t tau_max_ns);

/* Release capacity (ocb_free in the resource manager). Stretched entries on
 * that CPU are relaxed back toward tau_min where the cap allows. */
bool     irqf_ledger_release(irqf_ledger_t *l, uint32_t id);

const irqf_ledger_entry_t *irqf_ledger_get(const irqf_ledger_t *l, uint32_t id);

/* ---- RC2 ownership (persistence and restart) ---------------------------- */
/* Record the owning process of an admission; false if id is unknown. */
bool     irqf_ledger_set_owner(irqf_ledger_t *l, uint32_t id, int32_t pid, bool orphan);
/* An orphan (restored) entry of process pid with exactly these parameters, or
 * 0. Used so that a restarted ledger service never admits the same load twice. */
uint32_t irqf_ledger_find_orphan(const irqf_ledger_t *l, int32_t pid, uint32_t cpu,
                                 irqf_class_t cls, uint64_t cost_ns, uint64_t tau_min_ns,
                                 uint64_t tau_max_ns);

#endif
