/*
 * irqf_tele.h - seqlock-protected telemetry block (104 bytes, read-only for monitors).
 *
 * One writer (the driver's handler thread) and any number of readers in other
 * processes mapping the same shared memory read-only. Readers never block the
 * writer. C11 <stdatomic.h> fences give the ordering.
 *
 * Race freedom (audit A1, closes L-10): the payload is stored as twelve
 * _Atomic uint64_t words accessed with memory_order_relaxed, so a reader that
 * overlaps a write performs no data race (C11 5.1.2.4); the sequence check then
 * discards the torn copy. Ordering follows Boehm, 'Can seqlocks get along with
 * programming language memory models?' (MSPC 2012): writer = seq odd (relaxed),
 * release fence, relaxed data stores, seq even (release); reader = seq (acquire),
 * relaxed data loads, acquire fence, seq (relaxed). The words must be lock-free
 * because readers live in other processes.
 */
#ifndef IRQF_TELE_H
#define IRQF_TELE_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t  state;          /* irqf_state_t */
    uint8_t  strikes;
    uint16_t crashes;
    uint32_t reason;
    uint64_t t_ns;           /* time of this snapshot */
    uint64_t irqs;
    uint64_t passes;
    uint64_t holds;
    uint64_t quarantines;
    uint64_t probes;
    uint64_t stale_timers;
    uint64_t early_timers;
    uint64_t unproductive;
    uint64_t sentinel_passes;
    uint64_t u1_violations;
} irqf_tele_data_t;          /* 96 bytes */

#define IRQF_TELE_WORDS (sizeof(irqf_tele_data_t) / sizeof(uint64_t))   /* 12 */

typedef struct {
    _Atomic uint32_t seq;    /* odd while a write is in progress */
    uint32_t version;
    _Atomic uint64_t w[12];  /* irqf_tele_data_t, word by word */
} irqf_tele_t;               /* 104 bytes, byte layout identical to {seq, version, data} */

void irqf_tele_init(irqf_tele_t *t);
void irqf_tele_write(irqf_tele_t *t, const irqf_tele_data_t *src);
/* Returns false if no consistent snapshot was obtained in max_tries. */
bool irqf_tele_read(const irqf_tele_t *t, irqf_tele_data_t *dst, unsigned max_tries);

#endif
