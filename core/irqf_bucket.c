/* irqf_bucket.c - see irqf_bucket.h */
#include "irqf_bucket.h"

bool irqf_bucket_init(irqf_bucket_t *b, uint64_t tau_ns, uint32_t burst, uint64_t now_ns)
{
    if (b == 0 || tau_ns == 0u || burst == 0u) {
        return false;
    }
    b->tau_ns = tau_ns;
    b->burst = burst;
    b->tokens = burst;
    b->epoch_ns = now_ns;
    return true;
}

/*
 * Credit whole elapsed tau periods only. The fractional remainder stays in
 * the epoch, so rounding can never create a token early. A clock that goes
 * backwards credits nothing.
 */
static void refill(irqf_bucket_t *b, uint64_t now_ns)
{
    if (now_ns <= b->epoch_ns) {
        return;
    }
    uint64_t k = (now_ns - b->epoch_ns) / b->tau_ns;
    if (k == 0u) {
        return;
    }
    if ((uint64_t)b->tokens + k >= (uint64_t)b->burst) {
        b->tokens = b->burst;
        b->epoch_ns = now_ns;          /* full: discard the fraction (conservative) */
    } else {
        b->tokens += (uint32_t)k;
        b->epoch_ns += k * b->tau_ns;  /* keep the fraction */
    }
}

bool irqf_bucket_take(irqf_bucket_t *b, uint64_t now_ns)
{
    refill(b, now_ns);
    if (b->tokens == 0u) {
        return false;
    }
    b->tokens--;
    return true;
}

uint64_t irqf_bucket_next_token(irqf_bucket_t *b, uint64_t now_ns)
{
    refill(b, now_ns);
    if (b->tokens > 0u) {
        return now_ns;
    }
    /* RC2 audit G2: saturate instead of wrapping near the end of the clock */
    return (b->tau_ns > UINT64_MAX - b->epoch_ns) ? UINT64_MAX : b->epoch_ns + b->tau_ns;
}

void irqf_bucket_reset(irqf_bucket_t *b, uint64_t now_ns)
{
    b->tokens = b->burst;
    b->epoch_ns = now_ns;
}
