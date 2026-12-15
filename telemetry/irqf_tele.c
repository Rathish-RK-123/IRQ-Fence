/* irqf_tele.c - see irqf_tele.h (audit A1: race-free seqlock) */
#include <string.h>
#include "irqf_tele.h"

_Static_assert(sizeof(irqf_tele_data_t) == 96, "telemetry payload must be 96 bytes");
_Static_assert(sizeof(irqf_tele_t) == 104, "telemetry block must be 104 bytes");
_Static_assert(IRQF_TELE_WORDS == 12u, "payload must be twelve 64-bit words");
_Static_assert(sizeof(_Atomic uint64_t) == sizeof(uint64_t), "atomic word must not change layout");
_Static_assert(ATOMIC_LONG_LOCK_FREE == 2 || ATOMIC_LLONG_LOCK_FREE == 2,
               "64-bit atomics must be lock-free: readers are other processes");

/* Audit A4: the block is shared memory that a monitor may already be reading
 * (for example across a driver restart), so initialisation must itself be a
 * seqlock write: atomic_init() is a non-atomic store and would race with such
 * a reader. The sequence keeps counting from its old value (always left even
 * by a writer) instead of being reset, so a reader can never mistake an old
 * even value for the new one. A fresh shm object reads as zero. */
void irqf_tele_init(irqf_tele_t *t)
{
    uint32_t s = atomic_load_explicit(&t->seq, memory_order_relaxed);
    s &= ~1u;                                   /* a writer that died mid-write left it odd */
    atomic_store_explicit(&t->seq, s + 1u, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
    for (size_t i = 0u; i < IRQF_TELE_WORDS; i++) {
        atomic_store_explicit(&t->w[i], 0u, memory_order_relaxed);
    }
    t->version = 1u;                            /* never read by irqf_tele_read() */
    atomic_store_explicit(&t->seq, s + 2u, memory_order_release);
}

void irqf_tele_write(irqf_tele_t *t, const irqf_tele_data_t *src)
{
    uint64_t w[IRQF_TELE_WORDS];
    memcpy(w, src, sizeof w);
    uint32_t s = atomic_load_explicit(&t->seq, memory_order_relaxed);   /* single writer */
    atomic_store_explicit(&t->seq, s + 1u, memory_order_relaxed);       /* odd: writing */
    atomic_thread_fence(memory_order_release);   /* seq odd is ordered before any data store */
    for (size_t i = 0u; i < IRQF_TELE_WORDS; i++) {
        atomic_store_explicit(&t->w[i], w[i], memory_order_relaxed);
    }
    atomic_store_explicit(&t->seq, s + 2u, memory_order_release);       /* even: stable */
}

bool irqf_tele_read(const irqf_tele_t *t, irqf_tele_data_t *dst, unsigned max_tries)
{
    uint64_t w[IRQF_TELE_WORDS];
    for (unsigned n = 0u; n < max_tries; n++) {
        uint32_t s1 = atomic_load_explicit(&t->seq, memory_order_acquire);
        if (s1 & 1u) {
            continue;
        }
        for (size_t i = 0u; i < IRQF_TELE_WORDS; i++) {
            w[i] = atomic_load_explicit(&t->w[i], memory_order_relaxed);
        }
        atomic_thread_fence(memory_order_acquire);   /* data loads before the re-check */
        uint32_t s2 = atomic_load_explicit(&t->seq, memory_order_relaxed);
        if (s1 == s2) {
            memcpy(dst, w, sizeof w);
            return true;
        }
    }
    return false;
}