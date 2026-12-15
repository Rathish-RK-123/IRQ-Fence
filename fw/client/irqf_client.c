/* irqf_client.c - see include/irqf/irqf_client.h. QNX Neutrino. */
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>
#include "../../include/irqf/irqf_client.h"
#include "../qnx/irqf_proto.h"

struct irqf_client {
    pthread_rwlock_t lk;   /* readers: every call; writer: reconnect / close */
    int  coid;
    char name[64];
};

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int xfer(irqf_client_t *c, const void *req, size_t qn, irqf_msg_rep_t *rep,
                void *data, size_t dn)
{
    iov_t si, ri[2];
    SETIOV(&si, (void *)(uintptr_t)req, qn);     /* iov_t is not const; only read */
    SETIOV(&ri[0], rep, sizeof *rep);
    SETIOV(&ri[1], data, dn);
    memset(rep, 0, sizeof *rep);
    pthread_rwlock_rdlock(&c->lk);
    int coid = c->coid;
    long r = coid == -1 ? -1 : MsgSendv(coid, &si, 1, ri, data != NULL ? 2 : 1);
    int err = errno;
    pthread_rwlock_unlock(&c->lk);
    if (coid == -1) {
        return IRQF_E_UNAVAIL;
    }
    if (r == -1) {
        /* EINVAL/ENOSYS: the server rejected the message. Anything else
         * (ESRCH, EBADF, EINTR...): the service is gone or unreachable. */
        return (err == EINVAL || err == ENOSYS) ? IRQF_E_INVAL : IRQF_E_UNAVAIL;
    }
    return rep->status;
}

static int simple(irqf_client_t *c, uint16_t op, uint32_t h, uint64_t a, uint32_t b, uint32_t cc,
                  uint32_t *pending)
{
    irqf_msg_hdr_t m = { IRQF_MSG_TYPE, op, h, a, b, cc };
    irqf_msg_rep_t r;
    int st = xfer(c, &m, sizeof m, &r, NULL, 0u);
    if (pending != NULL) {
        *pending = r.pending;
    }
    return st < 0 ? st : (int)r.directives;
}

int irqf_client_open(irqf_client_t **out, const char *name)
{
    if (out == NULL) {
        return IRQF_E_INVAL;
    }
    *out = NULL;
    irqf_client_t *c = calloc(1u, sizeof *c);
    if (c == NULL) {
        return IRQF_E_UNAVAIL;
    }
    snprintf(c->name, sizeof c->name, "%s", name != NULL ? name : IRQF_SVC_DEFAULT_NAME);
    if (pthread_rwlock_init(&c->lk, NULL) != 0) {
        free(c);
        return IRQF_E_UNAVAIL;
    }
    c->coid = name_open(c->name, 0);
    if (c->coid == -1) {
        pthread_rwlock_destroy(&c->lk);
        free(c);
        return IRQF_E_UNAVAIL;
    }
    *out = c;
    return IRQF_OK;
}

int irqf_client_reconnect(irqf_client_t *c)
{
    pthread_rwlock_wrlock(&c->lk);
    if (c->coid != -1) {
        name_close(c->coid);
    }
    c->coid = name_open(c->name, 0);
    int ok = c->coid != -1;
    pthread_rwlock_unlock(&c->lk);
    return ok ? IRQF_OK : IRQF_E_UNAVAIL;
}

void irqf_client_close(irqf_client_t *c)
{
    if (c != NULL) {
        pthread_rwlock_wrlock(&c->lk);
        if (c->coid != -1) {
            name_close(c->coid);
            c->coid = -1;
        }
        pthread_rwlock_unlock(&c->lk);
        pthread_rwlock_destroy(&c->lk);
        free(c);
    }
}

int irqf_client_info(irqf_client_t *c, irqf_svc_info_t *out)
{
    irqf_msg_hdr_t m = { IRQF_MSG_TYPE, IRQF_OP_INFO, 0u, 0u, 0u, 0u };
    irqf_msg_rep_t r;
    memset(out, 0, sizeof *out);
    return xfer(c, &m, sizeof m, &r, out, sizeof *out);
}

int irqf_client_register(irqf_client_t *c, const irqf_reg_req_t *req, irqf_reg_rep_t *rep)
{
    irqf_msg_register_t m;
    memset(&m, 0, sizeof m);
    m.h.type = IRQF_MSG_TYPE;
    m.h.op = IRQF_OP_REGISTER;
    m.req = *req;
    irqf_msg_rep_t r;
    memset(rep, 0, sizeof *rep);
    int st = xfer(c, &m, sizeof m, &r, rep, sizeof *rep);
    if (st == IRQF_E_UNAVAIL || st == IRQF_E_INVAL) {
        rep->status = st;
    }
    return st;
}

int irqf_client_unregister(irqf_client_t *c, uint32_t h)
{ return simple(c, IRQF_OP_UNREGISTER, h, 0u, 0u, 0u, NULL); }
int irqf_client_event(irqf_client_t *c, uint32_t h, uint32_t *pending)
{ return simple(c, IRQF_OP_EVENT, h, 0u, 0u, 0u, pending); }
int irqf_client_service_done(irqf_client_t *c, uint32_t h, uint32_t result, uint64_t dur_ns, uint32_t *pending)
{ return simple(c, IRQF_OP_SERVICE_DONE, h, dur_ns, result, 0u, pending); }
int irqf_client_probe_done(irqf_client_t *c, uint32_t h, int ok, uint32_t *pending)
{ return simple(c, IRQF_OP_PROBE_DONE, h, 0u, ok ? 1u : 0u, 0u, pending); }
int irqf_client_fault(irqf_client_t *c, uint32_t h, uint32_t kind, int latch)
{ return simple(c, IRQF_OP_FAULT, h, 0u, kind, latch ? 1u : 0u, NULL); }
int irqf_client_health(irqf_client_t *c, uint32_t h, uint32_t health, uint32_t code)
{ return simple(c, IRQF_OP_HEALTH, h, 0u, health, code, NULL); }
int irqf_client_quarantine(irqf_client_t *c, uint32_t h, int latch)
{ return simple(c, IRQF_OP_QUARANTINE, h, 0u, 0u, latch ? 1u : 0u, NULL); }
int irqf_client_recover(irqf_client_t *c, uint32_t h)
{ return simple(c, IRQF_OP_RECOVER, h, 0u, 0u, 0u, NULL); }
int irqf_client_poll(irqf_client_t *c, uint32_t h)
{ return simple(c, IRQF_OP_POLL, h, 0u, 0u, 0u, NULL); }
int irqf_client_heartbeat(irqf_client_t *c, uint32_t h, uint32_t *pending)
{ return simple(c, IRQF_OP_HEARTBEAT, h, 0u, 0u, 0u, pending); }
int irqf_client_directive_failed(irqf_client_t *c, uint32_t h, uint32_t dirs, uint32_t code, uint32_t *pending)
{ return simple(c, IRQF_OP_DIRECTIVE_FAILED, h, 0u, dirs, code, pending); }

int irqf_client_tele(irqf_client_t *c, uint32_t h, irqf_reg_tele_t *out)
{
    irqf_msg_hdr_t m = { IRQF_MSG_TYPE, IRQF_OP_TELE, h, 0u, 0u, 0u };
    irqf_msg_rep_t r;
    return xfer(c, &m, sizeof m, &r, out, sizeof *out);
}

int irqf_client_history(irqf_client_t *c, uint32_t h, irqf_hist_t *out, uint32_t max, uint32_t *n)
{
    irqf_hist_t buf[IRQF_HIST_MAX];
    irqf_msg_hdr_t m = { IRQF_MSG_TYPE, IRQF_OP_HISTORY, h, 0u, 0u, 0u };
    irqf_msg_rep_t r;
    *n = 0u;
    int st = xfer(c, &m, sizeof m, &r, buf, sizeof buf);
    if (st == IRQF_OK) {
        uint32_t k = r.count < IRQF_HIST_MAX ? r.count : IRQF_HIST_MAX;
        uint32_t skip = k > max ? k - max : 0u;     /* keep the newest */
        memcpy(out, buf + skip, (k - skip) * sizeof buf[0]);
        *n = k - skip;
    }
    return st;
}

int irqf_client_lookup(irqf_client_t *c, const char *name, uint32_t *h)
{
    irqf_msg_lookup_t m;
    memset(&m, 0, sizeof m);
    m.h.type = IRQF_MSG_TYPE;
    m.h.op = IRQF_OP_LOOKUP;
    strncpy(m.name, name, IRQF_NAME_MAX - 1u);
    irqf_msg_rep_t r;
    int st = xfer(c, &m, sizeof m, &r, NULL, 0u);
    if (st == IRQF_OK) {
        *h = r.directives;
    }
    return st;
}

int irqf_client_list(irqf_client_t *c, irqf_reg_tele_t *out, uint32_t max, uint32_t *n)
{
    irqf_reg_tele_t buf[IRQF_REG_MAX];
    irqf_msg_hdr_t m = { IRQF_MSG_TYPE, IRQF_OP_LIST, 0u, 0u, 0u, 0u };
    irqf_msg_rep_t r;
    *n = 0u;
    int st = xfer(c, &m, sizeof m, &r, buf, sizeof buf);
    if (st == IRQF_OK) {
        uint32_t k = r.count < max ? r.count : max;
        k = k < IRQF_REG_MAX ? k : IRQF_REG_MAX;
        memcpy(out, buf, k * sizeof buf[0]);
        *n = k;
    }
    return st;
}

int irqf_client_notify(irqf_client_t *c, uint32_t h, struct sigevent *ev)
{
#if defined(_NTO_COF_REG_EVENTS)
    pthread_rwlock_rdlock(&c->lk);
    int rc = c->coid == -1 ? -1 : MsgRegisterEvent(ev, c->coid);
    pthread_rwlock_unlock(&c->lk);
    if (rc == -1) {
        return IRQF_E_UNAVAIL;
    }
#endif
    irqf_msg_notify_t m;
    memset(&m, 0, sizeof m);
    m.h.type = IRQF_MSG_TYPE;
    m.h.op = IRQF_OP_NOTIFY;
    m.h.handle = h;
    m.ev = *ev;
    irqf_msg_rep_t r;
    return xfer(c, &m, sizeof m, &r, NULL, 0u);
}

/* ---- directive executor ----------------------------------------------------
 * Carries out one directive set through the driver's own operations, in bit
 * order, reports PROBE and SERVICE results, reports any operation that failed,
 * and follows the directive sets those reports return. */
static int run_op(int (*op)(void *), void *ctx)
{
    return op != NULL ? op(ctx) : -1;          /* an operation not provided cannot run */
}

int irqf_client_execute(irqf_client_t *c, uint32_t h, int dirs, const irqf_drv_ops_t *ops,
                        void *ctx, irqf_exec_stats_t *st)
{
    int queue[4];
    int qn = 0, err = IRQF_OK;
    if (dirs < 0) {
        return dirs;
    }
    queue[qn++] = dirs;
    for (int guard = 0; qn > 0 && guard < 32; guard++) {
        int d = queue[0];
        memmove(queue, queue + 1, (size_t)(qn - 1) * sizeof queue[0]);
        qn--;
        if (d <= 0) {
            continue;
        }
        if (st != NULL) {
            st->sets++;
        }
        if (d & IRQF_D_ADVISORY) {
            if (st != NULL) {
                st->advisories++;
            }
            continue;                          /* OBSERVED: information only */
        }
        uint32_t failed = 0u, pend = 0u;
        int next = 0;
        if ((d & IRQF_D_MASK) && run_op(ops->mask, ctx) != 0)             failed |= IRQF_D_MASK;
        if ((d & IRQF_D_SOURCE_OFF) && run_op(ops->source_off, ctx) != 0) failed |= IRQF_D_SOURCE_OFF;
        if (d & IRQF_D_PROBE) {
            int ok = ops->probe != NULL ? ops->probe(ctx) : -1;
            if (st != NULL) {
                st->probes++;
            }
            if (ok < 0) {
                failed |= IRQF_D_PROBE;
            } else {
                next = irqf_client_probe_done(c, h, ok > 0, &pend);
            }
        }
        if (d & IRQF_D_SERVICE) {
            uint64_t t0 = now_ns();
            int res = ops->service != NULL ? ops->service(ctx) : -1;
            uint64_t dt = now_ns() - t0;
            if (st != NULL) {
                st->services++;
                st->svc_ns_last = dt;
            }
            if (res < 0 || res > (int)IRQF_SVC_RES_HAL_ERROR) {
                failed |= IRQF_D_SERVICE;
            } else {
                next = irqf_client_service_done(c, h, (uint32_t)res, dt, &pend);
            }
        }
        if ((d & IRQF_D_SOURCE_ON) && run_op(ops->source_on, ctx) != 0)   failed |= IRQF_D_SOURCE_ON;
        if ((d & IRQF_D_UNMASK) && run_op(ops->unmask, ctx) != 0)         failed |= IRQF_D_UNMASK;
        if (next < 0) {
            err = next;
        } else if (next > 0 && qn < 4) {
            queue[qn++] = next;
        }
        if (failed != 0u) {
            if (st != NULL) {
                st->failed_bits |= failed;
                st->failures++;
            }
            int f = irqf_client_directive_failed(c, h, failed, (uint32_t)errno, &pend);
            if (f < 0) {
                err = f;
            } else if (f > 0 && qn < 4) {
                queue[qn++] = f;               /* after the report's own follow-up */
            }
        }
    }
    return err;
}

const char *irqf_strerror(int e)
{
    switch (e) {
    case IRQF_OK:        return "ok";
    case IRQF_E_INVAL:   return "invalid request";
    case IRQF_E_NOTSUP:  return "capability or mode not supported";
    case IRQF_E_NOSPC:   return "registration table full";
    case IRQF_E_EXIST:   return "name registered by a live owner";
    case IRQF_E_NOENT:   return "unknown or stale handle";
    case IRQF_E_PERM:    return "not permitted for this caller";
    case IRQF_E_BUDGET:  return "CPU budget admission refused";
    case IRQF_E_STATE:   return "not valid in the current state";
    case IRQF_E_PROTO:   return "report without a matching directive";
    case IRQF_E_UNAVAIL: return "integration service unavailable";
    case IRQF_E_VERSION: return "API version mismatch";
    default:             return "?";
    }
}
