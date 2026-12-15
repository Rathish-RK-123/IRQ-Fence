/* irqf_qnx_line.c - see irqf_qnx_line.h. QNX Neutrino. */
#include <errno.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/siginfo.h>
#include "irqf_qnx_compat.h"
#include "irqf_qnx_line.h"

/* ---- kernel interrupt ---------------------------------------------------- */
int irqf_qnx_line_attach(irqf_qnx_line_t *l, int vector, int coid, int prio, int code)
{
    l->vector = vector;
    l->id = -1;
#if !IRQF_QNX_OWNED_SUPPORTED
    (void)coid; (void)prio; (void)code;
    errno = ENOTSUP;     /* no exclusive attach in this SDK: refuse (never share a line) */
    return -1;
#else
    if (vector < 0) {
        errno = EINVAL;
        return -1;
    }
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, prio, code, 0);
    unsigned flags = _NTO_INTR_FLAGS_EXCLUSIVE;
# if IRQF_QNX_HAVE_INTR_TRK_MSK
    flags |= _NTO_INTR_FLAGS_TRK_MSK;
# endif
# if IRQF_QNX_HAVE_INTR_NO_UNMASK
    flags |= _NTO_INTR_FLAGS_NO_UNMASK;
# endif
    int id = InterruptAttachEvent(vector, &ev, flags);
    if (id == -1) {
        return -1;
    }
    l->id = id;
# if !IRQF_QNX_HAVE_INTR_NO_UNMASK
    (void)InterruptMask(vector, id);      /* emulate NO_UNMASK: start masked (G4) */
# endif
    return 0;
#endif
}

static int kl_mask(void *ctx)
{
    irqf_qnx_line_t *l = ctx;
    return l->id == -1 ? -1 : InterruptMask(l->vector, l->id);
}

static int kl_unmask(void *ctx)
{
    irqf_qnx_line_t *l = ctx;
    return l->id == -1 ? -1 : InterruptUnmask(l->vector, l->id);
}

static void kl_detach(void *ctx)
{
    irqf_qnx_line_t *l = ctx;
    if (l->id != -1) {
        (void)InterruptDetach(l->id);
        l->id = -1;
    }
}

const irqf_line_ops_t irqf_qnx_line_ops = { kl_mask, kl_unmask, kl_detach };

/* ---- synthetic line -------------------------------------------------------- */
static void sl_deliver_locked(irqf_synth_line_t *l)
{
    if (l->attached && !l->masked && irqf_mock_asserted(l->dev)) {
        l->masked = true;                 /* 'kernel' masks on delivery */
        l->delivered++;
        (void)MsgSendPulse(l->coid, l->prio, l->code, 0);
    }
}

static void sl_assert(void *ctx)
{
    irqf_synth_line_t *l = ctx;
    pthread_mutex_lock(&l->mu);
    sl_deliver_locked(l);
    pthread_mutex_unlock(&l->mu);
}

int irqf_synth_line_attach(irqf_synth_line_t *l, irqf_mock_dev_t *dev, int coid, int prio, int code)
{
    memset(l, 0, sizeof *l);
    if (pthread_mutex_init(&l->mu, NULL) != 0) {
        return -1;
    }
    l->masked = true;
    l->attached = true;
    l->coid = coid;
    l->prio = prio;
    l->code = code;
    l->dev = dev;
    dev->assert_cb = sl_assert;
    dev->assert_ctx = l;
    return 0;
}

static int sl_mask(void *ctx)
{
    irqf_synth_line_t *l = ctx;
    pthread_mutex_lock(&l->mu);
    l->masked = true;
    pthread_mutex_unlock(&l->mu);
    return 0;
}

static int sl_unmask(void *ctx)
{
    irqf_synth_line_t *l = ctx;
    pthread_mutex_lock(&l->mu);
    l->masked = false;
    sl_deliver_locked(l);                 /* level-triggered: re-asserts at once */
    pthread_mutex_unlock(&l->mu);
    return 0;
}

static void sl_detach(void *ctx)
{
    irqf_synth_line_t *l = ctx;
    pthread_mutex_lock(&l->mu);
    l->attached = false;
    l->masked = true;
    pthread_mutex_unlock(&l->mu);
}

const irqf_line_ops_t irqf_synth_line_ops = { sl_mask, sl_unmask, sl_detach };
