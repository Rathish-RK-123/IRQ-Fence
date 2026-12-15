/* irqf_client.c - see include/irqf/irqf_client.h. QNX Neutrino. */
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include "../../include/irqf/irqf_client.h"
#include "../qnx/irqf_proto.h"

struct irqf_client {
    int coid;
};

static int xfer(irqf_client_t *c, const void *req, size_t qn, irqf_msg_rep_t *rep,
                void *data, size_t dn)
{
    iov_t si, ri[2];
    SETIOV(&si, (void *)(uintptr_t)req, qn);     /* iov_t is not const; only read */
    SETIOV(&ri[0], rep, sizeof *rep);
    SETIOV(&ri[1], data, dn);
    memset(rep, 0, sizeof *rep);
    if (MsgSendv(c->coid, &si, 1, ri, data != NULL ? 2 : 1) == -1) {
        return (errno == EINVAL || errno == ENOSYS) ? IRQF_E_INVAL : IRQF_E_UNAVAIL;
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
    irqf_client_t *c = calloc(1u, sizeof *c);
    if (c == NULL) {
        return IRQF_E_UNAVAIL;
    }
    c->coid = name_open(name != NULL ? name : IRQF_SVC_DEFAULT_NAME, 0);
    if (c->coid == -1) {
        free(c);
        return IRQF_E_UNAVAIL;
    }
    *out = c;
    return IRQF_OK;
}

void irqf_client_close(irqf_client_t *c)
{
    if (c != NULL) {
        name_close(c->coid);
        free(c);
    }
}

int irqf_client_info(irqf_client_t *c, irqf_svc_info_t *out)
{
    irqf_msg_hdr_t m = { IRQF_MSG_TYPE, IRQF_OP_INFO, 0u, 0u, 0u, 0u };
    irqf_msg_rep_t r;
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
    if (st == IRQF_E_UNAVAIL) {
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

int irqf_client_tele(irqf_client_t *c, uint32_t h, irqf_reg_tele_t *out)
{
    irqf_msg_hdr_t m = { IRQF_MSG_TYPE, IRQF_OP_TELE, h, 0u, 0u, 0u };
    irqf_msg_rep_t r;
    return xfer(c, &m, sizeof m, &r, out, sizeof *out);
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
    int st = xfer(c, &m, sizeof m, &r, buf, sizeof buf);
    if (st == IRQF_OK) {
        uint32_t k = r.count < max ? r.count : max;
        memcpy(out, buf, k * sizeof buf[0]);
        *n = k;
    }
    return st;
}

int irqf_client_notify(irqf_client_t *c, uint32_t h, struct sigevent *ev)
{
#if defined(_NTO_COF_REG_EVENTS)
    if (MsgRegisterEvent(ev, c->coid) == -1) {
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

const char *irqf_strerror(int e)
{
    switch (e) {
    case IRQF_OK:        return "ok";
    case IRQF_E_INVAL:   return "invalid request";
    case IRQF_E_NOTSUP:  return "capability or mode not supported";
    case IRQF_E_NOSPC:   return "registration table full";
    case IRQF_E_EXIST:   return "name registered by a live owner";
    case IRQF_E_NOENT:   return "unknown or stale handle";
    case IRQF_E_PERM:    return "not the owner";
    case IRQF_E_BUDGET:  return "CPU budget admission refused";
    case IRQF_E_STATE:   return "not valid in the current state";
    case IRQF_E_PROTO:   return "report without a matching directive";
    case IRQF_E_UNAVAIL: return "integration service unavailable";
    case IRQF_E_VERSION: return "API version mismatch";
    default:             return "?";
    }
}
