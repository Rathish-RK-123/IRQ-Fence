/* irqf_mock_driver.c - see irqf_mock_driver.h. QNX Neutrino. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/siginfo.h>
#include <time.h>
#include <unistd.h>
#include "../../adapters/mock/irqf_mock_dev.h"
#include "irqf_mock_driver.h"
#include "irqf_qnx_compat.h"
#include "irqf_qnx_line.h"

#define C_IRQ    (_PULSE_CODE_MINAVAIL + 0)
#define C_GEN    (_PULSE_CODE_MINAVAIL + 1)
#define C_STORM  (_PULSE_CODE_MINAVAIL + 2)
#define C_END    (_PULSE_CODE_MINAVAIL + 3)
#define C_NOTIFY (_PULSE_CODE_MINAVAIL + 4)
#define C_POLL   (_PULSE_CODE_MINAVAIL + 5)

typedef struct {
    const irqf_mockdrv_opts_t *o;
    irqf_mockdrv_res_t *r;
    irqf_client_t *c;
    uint32_t h;
    irqf_mock_dev_t dev;
    irqf_synth_line_t line;
} drv_t;

static int timer_at(int coid, int prio, int code, long first_ns, long period_ns, timer_t *t)
{
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, prio, code, 0);
    struct itimerspec it;
    memset(&it, 0, sizeof it);
    if (first_ns <= 0) {
        first_ns = 1;
    }
    it.it_value.tv_sec = first_ns / 1000000000L;
    it.it_value.tv_nsec = first_ns % 1000000000L;
    it.it_interval.tv_sec = period_ns / 1000000000L;
    it.it_interval.tv_nsec = period_ns % 1000000000L;
    if (timer_create(CLOCK_MONOTONIC, &ev, t) != 0) {
        return -1;
    }
    return timer_settime(*t, 0, &it, NULL);
}

/* Execute one directive set in bit order; follow-ups (from service/probe
 * reports) are executed after the current set, as the governor does. */
static void execute(drv_t *d, int dir)
{
    for (int depth = 0; dir > 0 && depth < 16; depth++) {
        int next = 0;
        uint32_t pend = 0u;
        d->r->directive_sets++;
        if (dir & IRQF_D_ADVISORY) {
            if (d->o->verbose) {
                printf("mockdrv %s: advisory directives 0x%x (observed mode: not enforced)\n", d->o->name, (unsigned)dir);
            }
            return;
        }
        if (dir & IRQF_D_MASK)       irqf_synth_line_ops.mask(&d->line);
        if (dir & IRQF_D_SOURCE_OFF) irqf_mock_dev_ops.source_off(&d->dev);
        if (dir & IRQF_D_PROBE) {
            bool ok = irqf_mock_dev_ops.probe(&d->dev);
            d->r->probes++;
            next = irqf_client_probe_done(d->c, d->h, ok, &pend);
        }
        if (dir & IRQF_D_SERVICE) {
            if (d->o->die_at_service > 0 && d->r->services + 1u == (uint64_t)d->o->die_at_service) {
                fprintf(stderr, "mockdrv %s: [SYNTHETIC] dying with a SERVICE directive outstanding\n", d->o->name);
                _exit(3);
            }
            uint64_t t0 = irqf_qnx_now_ns();
            irqf_svc_t res = irqf_mock_dev_ops.service(&d->dev);
            uint64_t t1 = irqf_qnx_now_ns();
            d->r->services++;
            next = irqf_client_service_done(d->c, d->h, (uint32_t)res, t1 - t0, &pend);
        }
        if (dir & IRQF_D_SOURCE_ON)  irqf_mock_dev_ops.source_on(&d->dev);
        if (dir & IRQF_D_UNMASK)     irqf_synth_line_ops.unmask(&d->line);
        if (next < 0) {
            d->r->errors++;
            d->r->last_err = next;
            return;
        }
        dir = next;
    }
}

int irqf_mockdrv_run(const irqf_mockdrv_opts_t *o, irqf_mockdrv_res_t *r)
{
    memset(r, 0, sizeof *r);
    drv_t d;
    memset(&d, 0, sizeof d);
    d.o = o;
    d.r = r;
    bool own_conn = o->conn == NULL;
    if (own_conn) {
        int e = irqf_client_open(&d.c, o->svc);
        if (e != IRQF_OK) {
            r->status = e;
            return e;
        }
    } else {
        d.c = o->conn;
    }
    int chid = ChannelCreate(0);
    int coid = chid == -1 ? -1 : ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (coid == -1) {
        r->status = IRQF_E_UNAVAIL;
        return r->status;
    }
    int prio = o->prio > 0 ? o->prio : 15;
    irqf_mock_init(&d.dev, NULL, NULL);
    d.dev.heal_after = o->heal_after;
    atomic_store(&d.dev.probe_fails, o->probe_fails);
    (void)irqf_synth_line_attach(&d.line, &d.dev, coid, prio, C_IRQ);   /* masked, source off (G4) */

    irqf_reg_req_t q;
    memset(&q, 0, sizeof q);
    q.api_version = IRQF_API_VERSION;
    snprintf(q.name, sizeof q.name, "%s", o->name);
    q.mode = o->mode;
    q.dcaps = o->dcaps;
    q.want_scaps = o->want_scaps;
    q.flags = o->flags;
    q.cpu = o->cpu;
    q.cost_ns = o->cost_ns;
    q.hold_window_ns = o->hold_window_ns;
    r->status = irqf_client_register(d.c, &q, &r->rep);
    if (r->status != IRQF_OK) {
        if (o->verbose) {
            printf("mockdrv %s: register refused: %s\n", o->name, irqf_strerror(r->status));
        }
        ConnectDetach(coid);
        ChannelDestroy(chid);
        if (own_conn) {
            irqf_client_close(d.c);
        }
        return r->status;
    }
    d.h = r->rep.handle;
    if (o->verbose) {
        printf("mockdrv %s: registered handle 0x%x mode %u dcaps 0x%x scaps 0x%x state %u directives 0x%x\n",
               o->name, d.h, r->rep.mode, r->rep.dcaps, r->rep.scaps, r->rep.state, r->rep.directives);
    }
    if (o->use_notify) {
        struct sigevent ev;
        SIGEV_PULSE_INIT(&ev, coid, prio, C_NOTIFY, 0);
        int e = irqf_client_notify(d.c, d.h, &ev);
        if (e != IRQF_OK) {
            r->errors++;
            r->last_err = e;
        }
    }
    if (r->rep.mode == IRQF_MODE_OBSERVED) {
        irqf_mock_dev_ops.source_on(&d.dev);               /* the driver's own start-up */
        irqf_synth_line_ops.unmask(&d.line);
    } else {
        execute(&d, (int)r->rep.directives);
    }

    timer_t tg, ts, te, tp;
    bool have_g = false, have_s = false, have_p = false;
    if (o->rate_hz > 0) {
        long ns = 1000000000L / o->rate_hz;
        have_g = timer_at(coid, prio - 1, C_GEN, ns, ns, &tg) == 0;
    }
    if (o->storm_at_ms >= 0) {
        have_s = timer_at(coid, prio - 1, C_STORM, (long)o->storm_at_ms * 1000000L, 0, &ts) == 0;
    }
    if (!o->use_notify) {
        have_p = timer_at(coid, prio - 1, C_POLL, 10000000L, 10000000L, &tp) == 0;
    }
    (void)timer_at(coid, prio, C_END, (long)(o->duration_ms > 0 ? o->duration_ms : 1000) * 1000000L, 0, &te);

    for (;;) {
        struct _pulse p;
        if (MsgReceivePulse(chid, &p, sizeof p, NULL) == -1) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (p.code == C_END) {
            break;
        }
        uint32_t pend = 0u;
        switch (p.code) {
        case C_IRQ: {
            r->events++;
            int dir = irqf_client_event(d.c, d.h, &pend);
            if (dir < 0) {
                r->errors++;
                r->last_err = dir;
            } else if (r->rep.mode == IRQF_MODE_OBSERVED) {
                /* OBSERVED: the driver services on its own authority and reports;
                 * IRQ-Fence only accounts and advises. */
                if (dir & IRQF_D_ADVISORY) {
                    r->advisories++;
                }
                uint64_t t0 = irqf_qnx_now_ns();
                irqf_svc_t res = irqf_mock_dev_ops.service(&d.dev);
                uint64_t t1 = irqf_qnx_now_ns();
                r->services++;
                int e = irqf_client_service_done(d.c, d.h, (uint32_t)res, t1 - t0, &pend);
                if (e < 0) {
                    r->errors++;
                    r->last_err = e;
                }
                irqf_synth_line_ops.unmask(&d.line);
            } else {
                execute(&d, dir);
            }
            break;
        }
        case C_GEN:
            irqf_mock_raise(&d.dev);
            break;
        case C_STORM:
            if (o->verbose) {
                printf("mockdrv %s: [SYNTHETIC] storm started\n", o->name);
            }
            irqf_mock_storm(&d.dev, true);
            break;
        case C_NOTIFY:
            r->notifies++;
            /* fall through */
        case C_POLL: {
            int dir;
            while ((dir = irqf_client_poll(d.c, d.h)) > 0) {
                r->polls++;
                execute(&d, dir);
            }
            if (dir < 0) {
                r->errors++;
                r->last_err = dir;
            }
            break;
        }
        default:
            break;
        }
    }
    if (have_g) timer_delete(tg);
    if (have_s) timer_delete(ts);
    if (have_p) timer_delete(tp);
    timer_delete(te);
    (void)irqf_client_tele(d.c, d.h, &r->tele);
    r->raised = atomic_load(&d.dev.raised);
    r->serviced = atomic_load(&d.dev.serviced);
    r->line_masked_at_end = d.line.masked;
    r->source_on_at_end = atomic_load(&d.dev.source_on);
    irqf_synth_line_ops.detach(&d.line);
    if (!o->keep_registered) {
        (void)irqf_client_unregister(d.c, d.h);
    }
    ConnectDetach(coid);
    ChannelDestroy(chid);
    if (own_conn) {
        irqf_client_close(d.c);
    }
    return IRQF_OK;
}
