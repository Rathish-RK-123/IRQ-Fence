/*
 * irqf_host.h - generic QNX host for an OWNED line (framework QNX layer).
 *
 * Hardware independent: it knows neither a register nor a vector. It provides
 * the QNX side of the governor (core/irqf_gov.h):
 *   - a private channel; every input is a pulse (interrupt event, one-shot
 *     token/backoff timer, 50 ms sentinel, STOP, RESET, RECOVER)
 *   - timer_create(CLOCK_MONOTONIC) one-shot (TIMER_PRECISE when permitted)
 *   - the persistent record: CRC-protected two-copy shared-memory region and
 *     the disk mirror (telemetry/irqf_record.c, irqf_mirror.c), fail-safe
 *     start (a corrupt record starts LATCHED)
 *   - seqlock telemetry in shared memory (<shm>.tele, readable by irqf-tele)
 *   - the run-phase byte and heartbeat the guard (guard/irqf_guard.c) uses
 *   - signals: SIGTERM/SIGINT -> STOP, SIGHUP -> RESET, SIGUSR1 -> RECOVER.
 *     They are first reset to SIG_DFL, then blocked and taken by sigwait(), so
 *     a SIGHUP that was ignored at start (nohup) is not lost (fixes L-50 for
 *     the generic host).
 *
 * Use: irqf_host_init() -> attach a line to h.coid with code IRQF_HOST_CODE_IRQ
 * (fw/qnx/irqf_qnx_line.h) -> irqf_host_run(). See fw/qnx/irqf_host_mock.c and
 * adapters/rpi4_pl011/irqf_host_pl011.c.
 */
#ifndef IRQF_HOST_H
#define IRQF_HOST_H

#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "../../core/irqf_gov.h"
#include "../../telemetry/irqf_record.h"
#include "../../telemetry/irqf_tele.h"

#define IRQF_HOST_CODE_IRQ      (_PULSE_CODE_MINAVAIL + 0)
#define IRQF_HOST_CODE_TIMER    (_PULSE_CODE_MINAVAIL + 1)
#define IRQF_HOST_CODE_SENTINEL (_PULSE_CODE_MINAVAIL + 2)
#define IRQF_HOST_CODE_STOP     (_PULSE_CODE_MINAVAIL + 3)
#define IRQF_HOST_CODE_RESET    (_PULSE_CODE_MINAVAIL + 4)
#define IRQF_HOST_CODE_RECOVER  (_PULSE_CODE_MINAVAIL + 5)
#define IRQF_HOST_CODE_USER     (_PULSE_CODE_MINAVAIL + 16) /* first code for adapters */

typedef struct {
    const char *tag;          /* log prefix, e.g. "irqf-host-mock" */
    const char *shm_name;     /* e.g. /irqf.mock: region; <name>.tele: telemetry */
    const char *mirror;       /* disk mirror of the record */
    irqf_cfg_t  cfg;
    int         prio;         /* handler priority (SCHED_FIFO) */
    int         duration_s;   /* 0 = until STOP */
    bool        quiet;
} irqf_host_cfg_t;

typedef struct irqf_host irqf_host_t;
/* adapter hook for its own pulse codes (>= IRQF_HOST_CODE_USER); may be NULL */
typedef void (*irqf_host_user_fn)(irqf_host_t *h, int code, int value, void *ctx);

struct irqf_host {
    irqf_host_cfg_t cfg;
    int chid, coid;
    timer_t tid, sid;
    bool precise;
    irqf_region_t *region;
    irqf_tele_t *tele;
    irqf_gov_t gov;
    irqf_env_ops_t env;
    sigset_t sigs;
    pthread_t sig_thread;
    /* restored record */
    uint32_t strikes, crashes;
    bool latched;
    irqf_reason_t why;
    irqf_host_user_fn user;
    void *user_ctx;
    uint64_t t_start;
};

/* Channel, signals, shared memory, timers, record. Returns 0 or -1 (message
 * printed). Does not attach any interrupt. */
int  irqf_host_init(irqf_host_t *h, const irqf_host_cfg_t *cfg);
/* Runs the governor until STOP / duration / detach. Returns the exit code
 * (0 = orderly stop). Prints a final summary line. */
int  irqf_host_run(irqf_host_t *h, const irqf_line_ops_t *line, void *line_ctx,
                   const irqf_dev_ops_t *dev, void *dev_ctx);
/* Cleanly undo init when a later step (e.g. the attach) failed. */
void irqf_host_abort(irqf_host_t *h);

#endif
