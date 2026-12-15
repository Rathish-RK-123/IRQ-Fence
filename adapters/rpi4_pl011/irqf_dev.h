/*
 * irqf_dev.h - client data path of devc-irqf (RC1): a resource-manager path
 * (e.g. /dev/ser9) through which ordinary clients read RX bytes and write TX
 * bytes of the fenced PL011.
 *
 * What this is and is not: it is a raw byte device served by the QNX
 * resource-manager framework in libc (checked against the installed 8.0
 * headers, evidence/rc1/headers_rc1_apis.txt). It is NOT io-char: the image
 * ships no io-char library or <sys/iochar.h>, so there is no termios, no line
 * discipline and no stty support (devctl falls back to the iofunc default).
 *
 * Threads (I3 is preserved): the handler thread alone touches registers. It
 * produces rx and consumes tx; the I/O thread created here consumes rx and
 * produces tx. Each ring therefore has one producer and one consumer
 * (uart/irqf_ring.h). The I/O thread never touches the UART.
 *
 *   read   returns available bytes; if none: EAGAIN with O_NONBLOCK, EIO if
 *          the line is LATCHED, otherwise the client blocks (reply later)
 *          until the handler signals new data. A signal unblocks it with EINTR.
 *   write  copies what fits into the TX ring (a short count is possible) and
 *          pokes the handler; EAGAIN if the ring is full, EIO if LATCHED.
 */
#ifndef IRQF_DEV_H
#define IRQF_DEV_H

#include <semaphore.h>
#include <stdatomic.h>
#include <stdint.h>
#include <sys/types.h>
#include "../../core/irqf_ring.h"

typedef struct {
    irqf_ring_t rx;               /* handler -> clients */
    irqf_ring_t tx;               /* clients -> handler */
    _Atomic int state;            /* irqf_state_t, published by the handler */
    int handler_coid;             /* where write() sends the TX pulse */
    int tx_code;                  /* that pulse's code */
    int prio;                     /* pulse priority */
    /* set by irqf_dev_start() */
    int io_coid;                  /* side-channel connection to the I/O thread */
    int rx_code;                  /* pulse code for "RX data or state change" */
    _Atomic uint64_t n_read, n_write, n_wake, n_unblock;
    /* RC2 pty bridge (irqf_pty_start; mutually exclusive with irqf_dev_start) */
    int pty_on;                   /* 1: RX wake-ups go to the bridge semaphore */
    sem_t pty_wake;
    int pty_master, pty_slave;
    int cfg_code;                 /* pulse code: a new line format is requested */
    _Atomic uint64_t cfg_req;     /* (generation << 32) | pl011 packed format */
    _Atomic uint64_t n_pty_in, n_pty_out, n_pty_drop, n_cfg_req, n_cfg_reject;
    _Atomic uint64_t n_pty_held;  /* RX bytes taken from the ring, not yet accepted by the tty */
} irqf_dev_t;

/* Attach `path` and start the I/O thread at priority io_prio. Needs
 * PROCMGR_AID_PATHSPACE (call before the driver drops it). Returns 0 or -1
 * with errno set. */
int  irqf_dev_start(irqf_dev_t *d, const char *path, mode_t mode, int io_prio);

/* RC2: serve the rings through a pseudo-terminal instead of a raw path. The
 * slave (/dev/ttypN, written to name) is a genuine io-char tty of the system
 * devc-pty, so termios, stty, canonical mode, echo and select work there. The
 * bridge threads move bytes between the pty master and the rings and watch the
 * termios of the line; a change of speed, size, parity, stop bits or RTS/CTS
 * is encoded (pl011_format_encode) and sent to the handler as a cfg_code pulse
 * (only the handler programs the PL011, I3). Needs no extra ability. */
int  irqf_pty_start(irqf_dev_t *d, int io_prio, char *name, size_t namelen);

/* Handler thread: tell the I/O thread that RX data arrived or the state
 * changed (wakes blocked readers). Never blocks. */
void irqf_dev_notify(irqf_dev_t *d);

#endif
