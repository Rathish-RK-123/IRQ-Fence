/* irqf_dev.c - see irqf_dev.h. QNX resource manager; single I/O thread. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/stat.h>

#include "../../core/irqf_fsm.h"
#include "irqf_dev.h"

#define MAX_WAIT 8
#define CHUNK    512u

static irqf_dev_t *g_d;
static dispatch_t *g_dpp;
static resmgr_connect_funcs_t g_cf;
static resmgr_io_funcs_t g_io;
static iofunc_attr_t g_attr;
/* Reply buffers. The I/O thread is the only thread using them, and the
 * resource-manager layer replies before it handles the next message. */
static uint8_t g_rbuf[CHUNK];
static uint8_t g_wbuf[CHUNK];

static struct {
    rcvid_t rcvid;               /* 0 = free */
    const void *ocb;
    size_t want;
} g_wait[MAX_WAIT];

static int latched(void)
{
    return atomic_load_explicit(&g_d->state, memory_order_relaxed) == (int)IRQF_LATCHED;
}

/* Reply to blocked readers in arrival order while data lasts. */
static void serve_waiters(void)
{
    for (int i = 0; i < MAX_WAIT; i++) {
        if (g_wait[i].rcvid == 0) {
            continue;
        }
        size_t want = g_wait[i].want < CHUNK ? g_wait[i].want : CHUNK;
        size_t n = irqf_ring_get(&g_d->rx, g_rbuf, want);
        if (n != 0u) {
            (void)MsgReply(g_wait[i].rcvid, (long)n, g_rbuf, n);
            atomic_fetch_add_explicit(&g_d->n_read, 1u, memory_order_relaxed);
        } else if (latched()) {
            (void)MsgError(g_wait[i].rcvid, EIO);
        } else {
            continue;
        }
        g_wait[i].rcvid = 0;
    }
}

static int on_notify(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)ctp; (void)code; (void)flags; (void)handle;
    atomic_fetch_add_explicit(&g_d->n_wake, 1u, memory_order_relaxed);
    serve_waiters();
    return 0;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int st = iofunc_read_verify(ctp, msg, (iofunc_ocb_t *)ocb, NULL);
    if (st != EOK) {
        return st;
    }
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
        return ENOSYS;
    }
    size_t want = (size_t)_IO_READ_GET_NBYTES(msg);
    if (want == 0u) {
        _IO_SET_READ_NBYTES(ctp, 0);
        return _RESMGR_NPARTS(0);
    }
    if (want > CHUNK) {
        want = CHUNK;
    }
    size_t n = irqf_ring_get(&g_d->rx, g_rbuf, want);
    if (n != 0u) {
        atomic_fetch_add_explicit(&g_d->n_read, 1u, memory_order_relaxed);
        _IO_SET_READ_NBYTES(ctp, (long)n);
        SETIOV(ctp->iov, g_rbuf, n);
        return _RESMGR_NPARTS(1);
    }
    if (latched()) {
        return EIO;
    }
    if (((iofunc_ocb_t *)ocb)->ioflag & O_NONBLOCK) {
        return EAGAIN;
    }
    for (int i = 0; i < MAX_WAIT; i++) {
        if (g_wait[i].rcvid == 0) {
            g_wait[i].rcvid = ctp->rcvid;
            g_wait[i].ocb = ocb;
            g_wait[i].want = want;
            return _RESMGR_NOREPLY;          /* replied by serve_waiters() */
        }
    }
    return EAGAIN;                           /* too many blocked readers */
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    int st = iofunc_write_verify(ctp, msg, (iofunc_ocb_t *)ocb, NULL);
    if (st != EOK) {
        return st;
    }
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
        return ENOSYS;
    }
    if (latched()) {
        return EIO;
    }
    size_t total = (size_t)_IO_WRITE_GET_NBYTES(msg);
    size_t done = 0u;
    while (done < total) {
        size_t chunk = total - done < CHUNK ? total - done : CHUNK;
        ssize_t got = resmgr_msgget(ctp, g_wbuf, chunk, sizeof(msg->i) + done);
        if (got <= 0) {
            break;
        }
        size_t put = irqf_ring_put(&g_d->tx, g_wbuf, (size_t)got);
        done += put;
        if (put < (size_t)got) {
            break;                           /* ring full: short write */
        }
    }
    if (done == 0u && total != 0u) {
        return EAGAIN;
    }
    if (done != 0u) {
        (void)MsgSendPulse(g_d->handler_coid, g_d->prio, g_d->tx_code, 0);
        atomic_fetch_add_explicit(&g_d->n_write, 1u, memory_order_relaxed);
    }
    _IO_SET_WRITE_NBYTES(ctp, (long)done);
    return _RESMGR_NPARTS(0);
}

/* A blocked reader got a signal (or a timeout): reply EINTR so it can run. */
static int io_unblock(resmgr_context_t *ctp, io_pulse_t *msg, RESMGR_OCB_T *ocb)
{
    for (int i = 0; i < MAX_WAIT; i++) {
        if (g_wait[i].rcvid != 0 && g_wait[i].rcvid == ctp->rcvid) {
            (void)MsgError(g_wait[i].rcvid, EINTR);
            g_wait[i].rcvid = 0;
            atomic_fetch_add_explicit(&g_d->n_unblock, 1u, memory_order_relaxed);
            return _RESMGR_NOREPLY;
        }
    }
    return iofunc_unblock_default(ctp, msg, (iofunc_ocb_t *)ocb);
}

static int io_close_ocb(resmgr_context_t *ctp, void *reserved, RESMGR_OCB_T *ocb)
{
    for (int i = 0; i < MAX_WAIT; i++) {
        if (g_wait[i].rcvid != 0 && g_wait[i].ocb == ocb) {
            (void)MsgError(g_wait[i].rcvid, EBADF);
            g_wait[i].rcvid = 0;
        }
    }
    return iofunc_close_ocb_default(ctp, reserved, (iofunc_ocb_t *)ocb);
}

static void *io_thread(void *arg)
{
    dispatch_context_t *ctp = arg;
    for (;;) {
        dispatch_context_t *n = dispatch_block(ctp);
        if (n == NULL) {
            if (errno == EINTR) {
                continue;
            }
            perror("devc-irqf: dispatch_block");
            return NULL;
        }
        ctp = n;
        (void)dispatch_handler(ctp);
    }
}

int irqf_dev_start(irqf_dev_t *d, const char *path, mode_t mode, int io_prio)
{
    g_d = d;
    irqf_ring_init(&d->rx);
    irqf_ring_init(&d->tx);
    g_dpp = dispatch_create();
    if (g_dpp == NULL) {
        return -1;
    }
    resmgr_attr_t ra;
    memset(&ra, 0, sizeof ra);
    ra.nparts_max = 1;
    ra.msg_max_size = 2048;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &g_cf, _RESMGR_IO_NFUNCS, &g_io);
    g_io.read = io_read;
    g_io.write = io_write;
    g_io.read64 = io_read;         /* QNX 8: the 64-bit variants share the layout */
    g_io.write64 = io_write;
    g_io.unblock = io_unblock;
    g_io.close_ocb = io_close_ocb;
    iofunc_attr_init(&g_attr, (mode_t)(S_IFCHR | (mode & 0777u)), NULL, NULL);
    if (resmgr_attach(g_dpp, &ra, path, _FTYPE_ANY, 0, &g_cf, &g_io, &g_attr) == -1) {
        return -1;
    }
    d->rx_code = pulse_attach(g_dpp, MSG_FLAG_ALLOC_PULSE, 0, on_notify, NULL);
    if (d->rx_code == -1) {
        return -1;
    }
    d->io_coid = message_connect(g_dpp, MSG_FLAG_SIDE_CHANNEL);
    if (d->io_coid == -1) {
        return -1;
    }
    dispatch_context_t *ctp = dispatch_context_alloc(g_dpp);
    if (ctp == NULL) {
        return -1;
    }
    pthread_attr_t at;
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = io_prio;
    (void)pthread_attr_init(&at);
    (void)pthread_attr_setinheritsched(&at, PTHREAD_EXPLICIT_SCHED);
    (void)pthread_attr_setschedpolicy(&at, SCHED_FIFO);
    (void)pthread_attr_setschedparam(&at, &sp);
    pthread_t t;
    int rc = pthread_create(&t, &at, io_thread, ctp);
    (void)pthread_attr_destroy(&at);
    if (rc != 0) {
        errno = rc;
        return -1;
    }
    return 0;
}

void irqf_dev_notify(irqf_dev_t *d)
{
    if (d->pty_on) {
        (void)sem_post(&d->pty_wake);     /* never blocks */
        return;
    }
    if (d->io_coid != -1) {
        (void)MsgSendPulse(d->io_coid, d->prio, d->rx_code, 0);
    }
}
