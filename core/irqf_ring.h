/*
 * irqf_ring.h - single-producer / single-consumer byte ring (C11 atomics).
 *
 * Used by devc-irqf's data path (-s path): the handler thread produces RX bytes
 * and consumes TX bytes; the I/O (resource-manager) thread does the opposite.
 * One ring per direction, so each ring has exactly one producer thread and one
 * consumer thread.
 *
 * Race freedom (C11 5.1.2.4): head is written only by the producer, tail only
 * by the consumer, both as _Atomic. The producer writes the buffer bytes and
 * then publishes them with a release store of head; the consumer reads head
 * with acquire before touching those bytes. Symmetrically, the consumer
 * releases tail after reading, and the producer acquires tail before reusing
 * the space. So every plain buffer access happens-before the conflicting
 * access in the other thread. Indices run freely (uint32_t wrap is defined)
 * and are masked by the power-of-two size.
 */
#ifndef IRQF_RING_H
#define IRQF_RING_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#define IRQF_RING_SIZE 4096u   /* power of two */

typedef struct {
    _Atomic uint32_t head;     /* producer-owned: next write index */
    _Atomic uint32_t tail;     /* consumer-owned: next read index */
    uint8_t buf[IRQF_RING_SIZE];
} irqf_ring_t;

void   irqf_ring_init(irqf_ring_t *r);
/* Producer side. Returns the number of bytes copied in (0..n). */
size_t irqf_ring_put(irqf_ring_t *r, const uint8_t *src, size_t n);
/* Consumer side. Returns the number of bytes copied out (0..n). */
size_t irqf_ring_get(irqf_ring_t *r, uint8_t *dst, size_t n);
/* Either side: bytes currently stored (a snapshot; exact for the consumer). */
size_t irqf_ring_count(irqf_ring_t *r);

#endif
