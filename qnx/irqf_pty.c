/*
 * irqf_pty.c - RC2 pty bridge: exposes the fenced PL011 as a genuine io-char
 * tty provided by the system's devc-pty (see irqf_dev.h, irqf_pty_start).
 *
 * Why a bridge: the QNX 8.0.0 image has no io-char library or <sys/iochar.h>
 * (io-char is linked statically into devc-serminiuart and devc-pty), so
 * devc-irqf cannot BE an io-char driver (docs/IOCHAR_INTEGRATION.md). devc-pty
 * IS one; through a pty the line gets the real termios/line-discipline
 * implementation of the OS instead of a re-implementation.
 *
 * Threads (both below the handler priority, neither touches the UART, I3):
 *   pty-in : poll(master) -> read -> tx ring (single producer) -> TX pulse.
 *            A full ring is back-pressure: the thread waits, so the tty layer
 *            blocks the writer (no loss on this direction).
 *   pty-out: woken by irqf_dev_notify() (sem_post from the handler) or every
 *            50 ms: rx ring (single consumer) -> write(master), non-blocking;
 *            bytes the tty cannot take are kept and retried (counted when
 *            dropped). Then tcgetattr(master) and, if the line format changed,
 *            one atomic cfg request + a pulse to the handler.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <sys/neutrino.h>

#include "../core/irqf_fsm.h"
#include "../uart/pl011.h"
#include "irqf_dev.h"

static int latched(const irqf_dev_t *d)
{
    return atomic_load_explicit(&((irqf_dev_t *)d)->state, memory_order_relaxed) == (int)IRQF_LATCHED;
}

static void nap_ms(unsigned ms)
{
    struct timespec ts = { 0, (long)ms * 1000000L };
    (void)nanosleep(&ts, NULL);
}

/* termios -> PL011 format. Returns false for what the PL011 cannot do. */
static bool termios_to_format(const struct termios *t, pl011_format_t *f)
{
    memset(f, 0, sizeof *f);
    f->baud = (uint32_t)cfgetospeed(t);   /* QNX speed_t is the numeric rate */
    switch (t->c_cflag & CSIZE) {
    case CS5: f->data_bits = 5u; break;
    case CS6: f->data_bits = 6u; break;
    case CS7: f->data_bits = 7u; break;
    default:  f->data_bits = 8u; break;
    }
    f->parity = (t->c_cflag & PARENB) ? ((t->c_cflag & PARODD) ? 'O' : 'E') : 'N';
#ifdef PARSTK
    /* mark/space ("stick") parity: the PL011 can do it (LCRH.SPS) but the
     * packed format does not carry SPS; refuse rather than program the wrong
     * parity (stty par=mark|space). */
    if ((t->c_cflag & PARENB) && (t->c_cflag & PARSTK)) {
        return false;
    }
#endif
    f->stop_bits = (t->c_cflag & CSTOPB) ? 2u : 1u;
#if defined(IHFLOW) && defined(OHFLOW)
    f->rtscts = (t->c_cflag & (IHFLOW | OHFLOW)) != 0u;
#elif defined(CRTSCTS)
    f->rtscts = (t->c_cflag & CRTSCTS) != 0u;
#endif
    return f->baud != 0u;
}

static void *pty_in(void *arg)
{
    irqf_dev_t *d = arg;
    uint8_t buf[256];
    for (;;) {
        struct pollfd p = { d->pty_master, POLLIN, 0 };
        if (poll(&p, 1, -1) <= 0) {
            if (errno != EINTR) {
                nap_ms(10u);
            }
            continue;
        }
        ssize_t n = read(d->pty_master, buf, sizeof buf);
        if (n <= 0) {
            if (n < 0 && errno != EAGAIN && errno != EINTR) {
                nap_ms(10u);
            }
            continue;
        }
        if (latched(d)) {
            /* LATCHED: the line is quarantined for good; output is discarded
             * and counted (the raw path answers EIO instead). */
            atomic_fetch_add_explicit(&d->n_pty_drop, (uint64_t)n, memory_order_relaxed);
            continue;
        }
        size_t off = 0u;
        while (off < (size_t)n) {
            size_t put = irqf_ring_put(&d->tx, buf + off, (size_t)n - off);
            off += put;
            if (put != 0u) {
                (void)MsgSendPulse(d->handler_coid, d->prio, d->tx_code, 0);
            }
            if (off < (size_t)n) {
                if (latched(d)) {
                    atomic_fetch_add_explicit(&d->n_pty_drop, (uint64_t)((size_t)n - off), memory_order_relaxed);
                    break;
                }
                nap_ms(1u);               /* back-pressure: wait for the handler to drain */
            }
        }
        atomic_fetch_add_explicit(&d->n_pty_in, (uint64_t)off, memory_order_relaxed);
    }
    return NULL;
}

static void *pty_out(void *arg)
{
    irqf_dev_t *d = arg;
    uint8_t buf[512];
    size_t have = 0u, done = 0u;
    struct termios last;
    memset(&last, 0, sizeof last);
    uint32_t last_packed = 0u, gen = 0u;
    for (;;) {
        struct timespec ts;
        (void)clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 50000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000L;
        }
        (void)sem_timedwait(&d->pty_wake, &ts);
        /* RX: ring -> master (non-blocking; keep what does not fit) */
        for (;;) {
            if (done == have) {
                have = irqf_ring_get(&d->rx, buf, sizeof buf);
                done = 0u;
                if (have == 0u) {
                    break;
                }
            }
            ssize_t w = write(d->pty_master, buf + done, have - done);
            if (w <= 0) {
                break;                    /* tty input queue full: retry next wake-up */
            }
            done += (size_t)w;
            atomic_fetch_add_explicit(&d->n_pty_out, (uint64_t)w, memory_order_relaxed);
        }
        atomic_store_explicit(&d->n_pty_held, (uint64_t)(have - done), memory_order_relaxed);
        /* termios watch */
        struct termios t;
        if (tcgetattr(d->pty_master, &t) == 0 &&
            (cfgetospeed(&t) != cfgetospeed(&last) || t.c_cflag != last.c_cflag)) {
            last = t;
            pl011_format_t f;
            uint32_t packed = 0u;
            if (termios_to_format(&t, &f) && pl011_format_encode(&f, PL011_UARTCLK_HZ, &packed)) {
                if (packed != last_packed) {
                    last_packed = packed;
                    gen++;
                    atomic_store_explicit(&d->cfg_req, ((uint64_t)gen << 32) | packed,
                                          memory_order_release);
                    atomic_fetch_add_explicit(&d->n_cfg_req, 1u, memory_order_relaxed);
                    (void)MsgSendPulse(d->handler_coid, d->prio, d->cfg_code, 0);
                }
            } else {
                atomic_fetch_add_explicit(&d->n_cfg_reject, 1u, memory_order_relaxed);
                fprintf(stderr, "devc-irqf: pty: line format not supported by the PL011 "
                                "(speed %ld); hardware unchanged\n", (long)cfgetospeed(&t));
            }
        }
    }
    return NULL;
}

static int start_thread(void *(*fn)(void *), void *arg, int prio)
{
    pthread_attr_t at;
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = prio;
    (void)pthread_attr_init(&at);
    (void)pthread_attr_setinheritsched(&at, PTHREAD_EXPLICIT_SCHED);
    (void)pthread_attr_setschedpolicy(&at, SCHED_FIFO);
    (void)pthread_attr_setschedparam(&at, &sp);
    pthread_t t;
    int rc = pthread_create(&t, &at, fn, arg);
    (void)pthread_attr_destroy(&at);
    if (rc != 0) {
        errno = rc;
        return -1;
    }
    return 0;
}

int irqf_pty_start(irqf_dev_t *d, int io_prio, char *name, size_t namelen)
{
    irqf_ring_init(&d->rx);
    irqf_ring_init(&d->tx);
    if (sem_init(&d->pty_wake, 0, 0) != 0) {
        return -1;
    }
    d->pty_master = posix_openpt(O_RDWR | O_NOCTTY);
    if (d->pty_master < 0 || grantpt(d->pty_master) != 0 || unlockpt(d->pty_master) != 0) {
        return -1;
    }
    const char *sn = ptsname(d->pty_master);
    if (sn == NULL || strlen(sn) >= namelen) {
        errno = ENAMETOOLONG;
        return -1;
    }
    strcpy(name, sn);
    /* Hold the slave open (the tty stays configured between clients) and
     * start it raw at the hardware's initial format, 115200 8N1: with the
     * internal loopback an echoing line discipline would feed every byte back
     * into itself. Clients may change all of this with stty / tcsetattr. */
    d->pty_slave = open(sn, O_RDWR | O_NOCTTY);
    struct termios t;
    if (d->pty_slave < 0 || tcgetattr(d->pty_slave, &t) != 0) {
        return -1;
    }
    t.c_iflag &= ~(tcflag_t)(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON);
    t.c_oflag &= ~(tcflag_t)OPOST;
    t.c_lflag &= ~(tcflag_t)(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    t.c_cflag &= ~(tcflag_t)(CSIZE | PARENB | CSTOPB);
    t.c_cflag |= CS8 | CREAD | CLOCAL;
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    (void)cfsetispeed(&t, 115200);
    (void)cfsetospeed(&t, 115200);
    if (tcsetattr(d->pty_slave, TCSANOW, &t) != 0) {
        return -1;
    }
    int fl = fcntl(d->pty_master, F_GETFL);
    if (fl == -1 || fcntl(d->pty_master, F_SETFL, fl | O_NONBLOCK) == -1) {
        return -1;
    }
    d->pty_on = 1;
    if (start_thread(pty_in, d, io_prio) != 0 || start_thread(pty_out, d, io_prio) != 0) {
        return -1;
    }
    return 0;
}
