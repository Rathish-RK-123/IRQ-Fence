/*
 * irqf_bucket.h - token bucket on interrupt service passes (theorem T1, guard G2).
 *
 * Portable C11, no OS dependencies. Time is a monotonic nanosecond count
 * supplied by the caller (CLOCK_MONOTONIC on QNX, a fake clock in host tests).
 *
 * Bound: in any window of length D the number of successful irqf_bucket_take()
 * calls is <= burst + floor(D / tau) + 1 (the proposal states the looser +2).
 */
#ifndef IRQF_BUCKET_H
#define IRQF_BUCKET_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint64_t tau_ns;    /* one token per tau */
    uint32_t burst;     /* B: bucket depth */
    uint32_t tokens;    /* current tokens, 0..burst */
    uint64_t epoch_ns;  /* time up to which refill has been credited */
} irqf_bucket_t;

/* Returns false if tau_ns == 0 or burst == 0. Bucket starts full. */
bool irqf_bucket_init(irqf_bucket_t *b, uint64_t tau_ns, uint32_t burst, uint64_t now_ns);

/* Take one token. G2: never succeeds without a token, whatever the caller's timer did. */
bool irqf_bucket_take(irqf_bucket_t *b, uint64_t now_ns);

/* Earliest time at which a token is (or will be) available. Returns now_ns if one is available. */
uint64_t irqf_bucket_next_token(irqf_bucket_t *b, uint64_t now_ns);

/* Refill to full and restart the epoch (used when leaving quarantine). */
void irqf_bucket_reset(irqf_bucket_t *b, uint64_t now_ns);

#endif
