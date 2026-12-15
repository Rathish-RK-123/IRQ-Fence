/* irqf_qnx_compat.c - see irqf_qnx_compat.h. QNX Neutrino. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/siginfo.h>
#include <sys/utsname.h>
#include <unistd.h>
#include "irqf_qnx_compat.h"

uint64_t irqf_qnx_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void *io_probe(void *arg)
{
    *(int *)arg = (ThreadCtl(_NTO_TCTL_IO, 0) != -1);
    return NULL;   /* the privilege dies with this thread */
}

void irqf_qnx_caps_probe(irqf_qnx_caps_t *c)
{
    memset(c, 0, sizeof *c);
    c->compiled_version = (uint32_t)_NTO_VERSION;
    c->verified = (_NTO_VERSION == IRQF_QNX_VERIFIED_VERSION);
    struct utsname u;
    if (uname(&u) == 0) {
        snprintf(c->sysname, sizeof c->sysname, "%s", u.sysname);
        snprintf(c->release, sizeof c->release, "%s", u.release);
        snprintf(c->version, sizeof c->version, "%s", u.version);
        snprintf(c->machine, sizeof c->machine, "%s", u.machine);
        char want[16];
        snprintf(want, sizeof want, "%u.%u.", c->compiled_version / 100u, (c->compiled_version / 10u) % 10u);
        c->runtime_matches = strncmp(c->release, want, strlen(want)) == 0;
    }
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    c->ncpu = n > 0 ? (int)n : 0;
    struct _clockperiod cp;
    if (ClockPeriod(CLOCK_REALTIME, NULL, &cp, 0) == 0) {
        c->tick_ns = (uint64_t)cp.nsec;
    }
    if (geteuid() == 0) {
        c->caps |= IRQF_QCAP_ROOT;
    }

    int chid = ChannelCreate(0);
    int coid = -1;
    if (chid != -1) {
        coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
        if (coid != -1 && MsgSendPulse(coid, -1, 1, 0) == 0) {
            struct _pulse p;
            uint64_t to = 100000000ull;
            TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &to, NULL);
            if (MsgReceivePulse(chid, &p, sizeof p, NULL) == 0 && p.code == 1) {
                c->caps |= IRQF_QCAP_CHANNEL;
            }
        }
    }
    if (coid != -1) {
        struct sigevent ev;
        SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, 2, 0);
        timer_t t;
        if (timer_create(CLOCK_MONOTONIC, &ev, &t) == 0) {
            c->caps |= IRQF_QCAP_TIMER;
#if IRQF_QNX_HAVE_TIMER_PRECISE
            struct itimerspec it;
            memset(&it, 0, sizeof it);
            it.it_value.tv_sec = 3600;            /* far future, deleted at once */
            if (timer_settime(t, TIMER_PRECISE, &it, NULL) == 0) {
                c->caps |= IRQF_QCAP_TIMER_PRECISE;
            }
#endif
            timer_delete(t);
        }
        ConnectDetach(coid);
    }
    if (chid != -1) {
        ChannelDestroy(chid);
    }

    char nm[48];
    snprintf(nm, sizeof nm, "/irqf.capsprobe.%d", (int)getpid());
    int fd = shm_open(nm, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd >= 0) {
        if (ftruncate(fd, 4096) == 0) {
            void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (p != MAP_FAILED) {
                c->caps |= IRQF_QCAP_SHM;
                munmap(p, 4096);
            }
        }
        close(fd);
        shm_unlink(nm);
    }

    pthread_t th;
    int io = 0;
    if (pthread_create(&th, NULL, io_probe, &io) == 0) {
        pthread_join(th, NULL);
        if (io) {
            c->caps |= IRQF_QCAP_IO_PRIV;
        }
    }
    if (access("/dev/name/local", F_OK) == 0) {
        c->caps |= IRQF_QCAP_NAME_SVC;
    }
#if IRQF_QNX_OWNED_SUPPORTED
    c->caps |= IRQF_QCAP_INTR_ATTACH;
#endif
#if IRQF_QNX_HAVE_REG_EVENTS
    c->caps |= IRQF_QCAP_REG_EVENTS;
#endif
}

static const char *cap_name(uint32_t bit)
{
    switch (bit) {
    case IRQF_QCAP_CHANNEL:       return "channel+pulses";
    case IRQF_QCAP_TIMER:         return "timer_create(CLOCK_MONOTONIC)";
    case IRQF_QCAP_TIMER_PRECISE: return "TIMER_PRECISE";
    case IRQF_QCAP_SHM:           return "shared memory";
    case IRQF_QCAP_IO_PRIV:       return "I/O privilege (ThreadCtl _NTO_TCTL_IO)";
    case IRQF_QCAP_NAME_SVC:      return "name service (/dev/name/local)";
    case IRQF_QCAP_INTR_ATTACH:   return "exclusive InterruptAttachEvent (compiled)";
    case IRQF_QCAP_REG_EVENTS:    return "MsgRegisterEvent (compiled)";
    case IRQF_QCAP_ROOT:          return "root";
    default:                      return "?";
    }
}

void irqf_qnx_caps_print(const irqf_qnx_caps_t *c, FILE *o)
{
    fprintf(o, "IRQ-Fence QNX capability report\n");
    fprintf(o, "  compiled for _NTO_VERSION %u (%s)\n", c->compiled_version,
            c->verified ? "verified release" : "UNVERIFIED release");
    fprintf(o, "  running on   %s %s %s %s (%s compiled release)\n", c->sysname, c->release,
            c->version, c->machine, c->runtime_matches ? "matches" : "DIFFERS FROM");
    fprintf(o, "  cpus %d, system tick %llu ns\n", c->ncpu, (unsigned long long)c->tick_ns);
    fprintf(o, "  compile-time: INTR_EXCLUSIVE=%d INTR_NO_UNMASK=%d INTR_TRK_MSK=%d TIMER_PRECISE=%d "
               "SCHED_SPORADIC=%d REG_EVENTS=%d AID_INTERRUPT=%d CHF_PRIVATE=%d\n",
            IRQF_QNX_HAVE_INTR_EXCLUSIVE, IRQF_QNX_HAVE_INTR_NO_UNMASK, IRQF_QNX_HAVE_INTR_TRK_MSK,
            IRQF_QNX_HAVE_TIMER_PRECISE, IRQF_QNX_HAVE_SCHED_SPORADIC, IRQF_QNX_HAVE_REG_EVENTS,
            IRQF_QNX_HAVE_AID_INTERRUPT, IRQF_QNX_HAVE_CHF_PRIVATE);
    for (uint32_t b = 1u; b <= IRQF_QCAP_ROOT; b <<= 1) {
        fprintf(o, "  %-3s %s\n", (c->caps & b) ? "yes" : "no", cap_name(b));
    }
}

bool irqf_qnx_require(const irqf_qnx_caps_t *c, uint32_t need, char *why, size_t n)
{
    uint32_t miss = need & ~c->caps;
    if (miss == 0u) {
        return true;
    }
    size_t off = (size_t)snprintf(why, n, "missing:");
    for (uint32_t b = 1u; b <= IRQF_QCAP_ROOT && off < n; b <<= 1) {
        if (miss & b) {
            off += (size_t)snprintf(why + off, n - off, " %s;", cap_name(b));
        }
    }
    return false;
}
