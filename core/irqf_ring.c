/* irqf_ring.c - see irqf_ring.h */
#include "irqf_ring.h"

_Static_assert((IRQF_RING_SIZE & (IRQF_RING_SIZE - 1u)) == 0u, "ring size must be a power of two");
_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "ring indices must be lock-free");

#define MASK (IRQF_RING_SIZE - 1u)

void irqf_ring_init(irqf_ring_t *r)
{
    atomic_init(&r->head, 0u);   /* before any other thread can see the ring */
    atomic_init(&r->tail, 0u);
}

size_t irqf_ring_put(irqf_ring_t *r, const uint8_t *src, size_t n)
{
    uint32_t h = atomic_load_explicit(&r->head, memory_order_relaxed);   /* own index */
    uint32_t t = atomic_load_explicit(&r->tail, memory_order_acquire);   /* space freed by consumer */
    size_t space = IRQF_RING_SIZE - (size_t)(uint32_t)(h - t);
    if (n > space) {
        n = space;
    }
    for (size_t i = 0u; i < n; i++) {
        r->buf[(h + (uint32_t)i) & MASK] = src[i];
    }
    atomic_store_explicit(&r->head, h + (uint32_t)n, memory_order_release);
    return n;
}

size_t irqf_ring_get(irqf_ring_t *r, uint8_t *dst, size_t n)
{
    uint32_t t = atomic_load_explicit(&r->tail, memory_order_relaxed);   /* own index */
    uint32_t h = atomic_load_explicit(&r->head, memory_order_acquire);   /* bytes published */
    size_t avail = (size_t)(uint32_t)(h - t);
    if (n > avail) {
        n = avail;
    }
    for (size_t i = 0u; i < n; i++) {
        dst[i] = r->buf[(t + (uint32_t)i) & MASK];
    }
    atomic_store_explicit(&r->tail, t + (uint32_t)n, memory_order_release);
    return n;
}

size_t irqf_ring_count(irqf_ring_t *r)
{
    uint32_t t = atomic_load_explicit(&r->tail, memory_order_acquire);
    uint32_t h = atomic_load_explicit(&r->head, memory_order_acquire);
    return (size_t)(uint32_t)(h - t);
}
