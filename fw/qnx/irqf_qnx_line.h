/*
 * irqf_qnx_line.h - interrupt event sources for the OWNED path (QNX).
 *
 * irqf_qnx_line_t   a QNX kernel interrupt attached with InterruptAttachEvent()
 *                   (pulse event, _NTO_INTR_FLAGS_EXCLUSIVE | NO_UNMASK |
 *                   TRK_MSK). The vector comes from configuration only; there
 *                   is no default. EXCLUSIVE makes the kernel refuse the attach
 *                   if any other handler owns the line: IRQ-Fence then stops
 *                   (it never shares or takes over a driver's interrupt).
 *                   Masking/unmasking use InterruptMask()/InterruptUnmask().
 *
 * irqf_synth_line_t a SYNTHETIC level-triggered line driven by a software
 *                   device (adapters/mock): same mask/unmask semantics, events
 *                   are pulses sent with MsgSendPulse(). Used for hardware-free
 *                   operation and tests; it never validates hardware behaviour.
 *
 * Both implement irqf_line_ops_t (core/irqf_gov.h).
 */
#ifndef IRQF_QNX_LINE_H
#define IRQF_QNX_LINE_H

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include "../../core/irqf_gov.h"
#include "../../adapters/mock/irqf_mock_dev.h"

typedef struct {
    int vector;
    int id;          /* InterruptAttachEvent() id, -1 when detached */
} irqf_qnx_line_t;

/* Needs I/O privilege in the calling thread (ThreadCtl(_NTO_TCTL_IO)) and the
 * INTERRUPT ability. Returns 0, or -1 with errno set (EBUSY: owned by another
 * driver, refused). The line is left masked. */
int irqf_qnx_line_attach(irqf_qnx_line_t *l, int vector, int coid, int prio, int code);
extern const irqf_line_ops_t irqf_qnx_line_ops;

typedef struct {
    pthread_mutex_t mu;
    bool masked, attached;
    int coid, prio, code;
    irqf_mock_dev_t *dev;
    uint64_t delivered;
} irqf_synth_line_t;

/* Starts masked. Installs itself as the device's assert callback. */
int irqf_synth_line_attach(irqf_synth_line_t *l, irqf_mock_dev_t *dev, int coid, int prio, int code);
extern const irqf_line_ops_t irqf_synth_line_ops;

#endif
