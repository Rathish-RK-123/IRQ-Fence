/*
 * irqf_ledgerd.c - ledger resource manager for IRQ-Fence (gate E8, invariant I2).
 *
 *   irqf-ledgerd [-p /dev/irqf/ledger] [-c cap_ppm] [-n ncpu] [-m mode_octal]
 *
 * Serves the admission ledger (ledger/irqf_ledger.c) at a path through the
 * QNX resource-manager framework in libc. The protocol is in
 * ledger/irqf_ledger_proto.h. Every API used here was checked against the
 * installed QNX 8.0 headers (evidence/pi/headers_resmgr*.txt).
 *
 * Concurrency: a single dispatch thread owns the ledger, so admissions are
 * serialised and all-or-nothing with no locking (I2). Admissions belong to
 * the open descriptor; close_ocb releases them, so a client that dies cannot
 * leak budget (the kernel closes its descriptors, which reaches close_ocb).
 *
 * Needs PROCMGR_AID_PATHSPACE to attach the path (root); after attaching it
 * denies itself SPAWN, FORK and PATHSPACE.
 *
 * RC2 persistence (-s dir, default /data/IRQ-Fence/var/ledger; -s none = off):
 * every change is written (ledger/irqf_ledger_store.c: A/B slots, tmp + fsync +
 * rename + directory fsync) BEFORE the client's write() is acknowledged. At
 * start the newest valid record is restored. Entries are restored as ORPHANS
 * owned by the recorded pid:
 *   - a record from another boot (boot id differs) restores no admissions:
 *     no process of a previous boot can hold one;
 *   - an orphan whose owner no longer exists is released (sweep every 1 s);
 *   - an orphan whose owner is alive keeps its budget (so nobody else can take
 *     it) until the owner exits or re-admits the same parameters, which adopts
 *     the entry instead of admitting it twice.
 * Reboot persistence is designed but NOT tested (needs approval).
 */
#include <signal.h>
#include <time.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include "../ledger/irqf_ledger_store.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/procmgr.h>

#include "../ledger/irqf_ledger.h"
#include "../ledger/irqf_ledger_proto.h"

#define MAX_CLIENTS 32
#define MAX_CMD     255

static irqf_ledger_t g_l;
static struct {
    const void          *ocb;    /* NULL = free slot */
    irqf_proto_client_t  c;
} g_cli[MAX_CLIENTS];
static char g_out[4096];         /* reply buffer: must outlive the handler (single thread) */

static const char *g_dir;        /* NULL = persistence off */
static uint64_t g_seq;           /* last sequence number written or loaded */
static uint64_t g_boot;          /* this boot's identity */
static uint32_t g_saved_gen;
static unsigned long g_saves, g_save_fail, g_swept;

/* Persist if anything changed. Returns 0, or -1 (state kept in memory, logged). */
static int persist(void)
{
    if (g_dir == NULL || g_l.gen == g_saved_gen) {
        return 0;
    }
    if (irqf_lstore_save(g_dir, &g_l, g_seq + 1u, g_boot) != 0) {
        g_save_fail++;
        fprintf(stderr, "irqf-ledgerd: SAVE FAILED (seq %llu): %s\n",
                (unsigned long long)(g_seq + 1u), strerror(errno));
        return -1;
    }
    g_seq++;
    g_saves++;
    g_saved_gen = g_l.gen;
    return 0;
}

static int pid_alive(int32_t pid)
{
    if (pid <= 0) {
        return 0;
    }
    return kill((pid_t)pid, 0) == 0 || errno == EPERM;   /* EPERM: exists, not ours */
}

/* Release orphans whose owner is gone. Returns the number released. */
static unsigned sweep(void)
{
    unsigned n = 0u;
    for (int i = 0; i < IRQF_LEDGER_MAX_ENTRIES; i++) {
        irqf_ledger_entry_t *e = &g_l.e[i];
        if (e->used && e->orphan && !pid_alive(e->owner_pid)) {
            uint32_t id = e->id;
            int32_t pid = e->owner_pid;
            (void)irqf_ledger_release(&g_l, id);
            fprintf(stderr, "irqf-ledgerd: released orphan id=%u (owner pid %d no longer exists)\n",
                    id, (int)pid);
            n++;
        }
    }
    g_swept += n;
    return n;
}

static int on_sweep(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)ctp; (void)code; (void)flags; (void)handle;
    if (sweep() != 0u) {
        (void)persist();
    }
    return 0;
}

static resmgr_connect_funcs_t g_cfuncs;
static resmgr_io_funcs_t      g_iofuncs;
static iofunc_attr_t          g_attr;

static irqf_proto_client_t *client_for(const void *ocb, int create)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (g_cli[i].ocb == ocb) {
            return &g_cli[i].c;
        }
    }
    if (!create) {
        return NULL;
    }
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (g_cli[i].ocb == NULL) {
            g_cli[i].ocb = ocb;
            irqf_proto_client_init(&g_cli[i].c);
            return &g_cli[i].c;
        }
    }
    return NULL;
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
    size_t nbytes = (size_t)_IO_WRITE_GET_NBYTES(msg);
    if (nbytes == 0u || nbytes > MAX_CMD) {
        return EINVAL;
    }
    char cmd[MAX_CMD];
    if (resmgr_msgget(ctp, cmd, nbytes, sizeof(msg->i)) != (ssize_t)nbytes) {
        return EIO;
    }
    irqf_proto_client_t *c = client_for(ocb, 1);
    if (c == NULL) {
        return EMFILE;               /* too many open descriptors */
    }
    int r = irqf_proto_exec_as(&g_l, c, cmd, nbytes, (int32_t)ctp->info.pid);
    ((iofunc_ocb_t *)ocb)->offset = 0;     /* the next read shows this result */
    if (r != EOK) {
        return r;                    /* write() fails with this errno; c->last says why */
    }
    if (persist() != 0) {
        /* Not durable: the admission stands in memory (the client is running on
         * it), but the client is told the state could not be saved. */
        size_t k = strlen(c->last);
        (void)snprintf(c->last + k, sizeof c->last - k, " NOT-PERSISTED");
    }
    _IO_SET_WRITE_NBYTES(ctp, (long)nbytes);
    return _RESMGR_NPARTS(0);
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
    iofunc_ocb_t *o = (iofunc_ocb_t *)ocb;
    size_t len = irqf_proto_render(&g_l, client_for(ocb, 0), g_out, sizeof g_out);
    size_t off = (o->offset < 0) ? len : (size_t)o->offset;
    size_t n = 0u;
    if (off < len) {
        size_t want = (size_t)_IO_READ_GET_NBYTES(msg);
        n = (len - off < want) ? len - off : want;
    }
    o->offset += (off_t)n;
    _IO_SET_READ_NBYTES(ctp, (long)n);
    if (n == 0u) {
        return _RESMGR_NPARTS(0);
    }
    SETIOV(ctp->iov, g_out + off, n);
    return _RESMGR_NPARTS(1);
}

static int io_close_ocb(resmgr_context_t *ctp, void *reserved, RESMGR_OCB_T *ocb)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (g_cli[i].ocb == ocb) {
            unsigned k = irqf_proto_client_close(&g_l, &g_cli[i].c);
            if (k != 0u) {
                fprintf(stderr, "irqf-ledgerd: descriptor closed, released %u admission(s)\n", k);
            }
            g_cli[i].ocb = NULL;
            (void)persist();
            break;
        }
    }
    return iofunc_close_ocb_default(ctp, reserved, (iofunc_ocb_t *)ocb);
}

int main(int argc, char **argv)
{
    const char *path = "/dev/irqf/ledger";
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    unsigned long cap = 200000ul;          /* 20 % of each CPU for interrupt work */
    unsigned long mode = 0600ul;
    long uid = -1, gid = -1;
    const char *dir = "/data/IRQ-Fence/var/ledger";
    int have_boot_override = 0;
    unsigned long long boot_override = 0u;
    int c;
    /* audit N1 (RC1): strict numbers; garbage is refused instead of becoming 0 */
#define NUM(var, lo, hi, base) do { char *e_ = NULL; errno = 0; \
        unsigned long long v_ = strtoull(optarg, &e_, (base)); \
        if (errno != 0 || e_ == optarg || *e_ != '\0' || optarg[0] == '-' || v_ < (lo) || v_ > (hi)) { \
            fprintf(stderr, "irqf-ledgerd: -%c %s: out of range [%llu, %llu]\n", c, optarg, \
                    (unsigned long long)(lo), (unsigned long long)(hi)); return 2; } \
        (var) = v_; } while (0)
    while ((c = getopt(argc, argv, "p:c:n:m:u:s:X:")) != -1) {
        unsigned long long v = 0u;
        switch (c) {
        case 'p': path = optarg; break;
        case 'c': NUM(v, 1u, 1000000u, 10); cap = (unsigned long)v; break;
        case 'n': NUM(v, 1u, IRQF_LEDGER_MAX_CPUS, 10); ncpu = (long)v; break;
        case 'm': NUM(v, 0u, 0777u, 8); mode = (unsigned long)v; break;
        case 's': dir = (strcmp(optarg, "none") == 0) ? NULL : optarg; break;
        case 'X': NUM(boot_override, 1u, UINT64_MAX, 10); have_boot_override = 1; break;  /* test only */
        case 'u': {
            char *e = NULL, *e2 = NULL;
            uid = strtol(optarg, &e, 10);
            gid = (e != NULL && *e == ':') ? strtol(e + 1, &e2, 10) : -1;
            if (e2 == NULL || *e2 != '\0') {
                uid = gid = 0;               /* rejected below */
            }
            break;
        }
        default:
            fprintf(stderr, "usage: irqf-ledgerd [-p path] [-c cap_ppm] [-n ncpu] [-m mode] [-u uid:gid]\n"
                            "                    [-s state_dir|none] [-X boot_id (test only)]\n");
            return 2;
        }
    }
#undef NUM
    if ((uid != -1 || gid != -1) && (uid <= 0 || gid <= 0)) {
        fprintf(stderr, "irqf-ledgerd: -u needs uid:gid, both > 0\n");
        return 2;
    }
    if (ncpu < 1 || ncpu > IRQF_LEDGER_MAX_CPUS || cap == 0ul || cap > 1000000ul) {
        fprintf(stderr, "irqf-ledgerd: bad ncpu (%ld) or cap (%lu)\n", ncpu, cap);
        return 2;
    }
    irqf_ledger_init(&g_l, (uint32_t)ncpu, (uint32_t)cap);

    /* RC2: restore persisted state (still root, so the directory can be made
     * and handed to the identity we drop to). */
    g_dir = dir;
    g_boot = have_boot_override ? (uint64_t)boot_override
                                : (uint64_t)SYSPAGE_ENTRY(qtime)->boot_time;
    if (g_dir != NULL) {
        if (mkdir(g_dir, 0700) != 0 && errno != EEXIST) {
            fprintf(stderr, "irqf-ledgerd: mkdir %s: %s\n", g_dir, strerror(errno));
            return 1;
        }
        if (uid > 0 && chown(g_dir, (uid_t)uid, (gid_t)gid) != 0) {
            fprintf(stderr, "irqf-ledgerd: chown %s: %s\n", g_dir, strerror(errno));
            return 1;
        }
        irqf_ledger_t saved;
        uint64_t seq = 0u, boot = 0u;
        irqf_lstore_report_t rep;
        irqf_lstore_st_t st = irqf_lstore_load(g_dir, &saved, &seq, &boot, &rep);
        fprintf(stderr, "irqf-ledgerd: state %s: slot A %s seq %llu, slot B %s seq %llu -> %s\n",
                g_dir, irqf_lstore_st_name(rep.st[0]), (unsigned long long)rep.seq[0],
                irqf_lstore_st_name(rep.st[1]), (unsigned long long)rep.seq[1],
                rep.chosen < 0 ? "none valid" : rep.chosen == 0 ? "using A" : "using B");
        g_seq = (rep.seq[0] > rep.seq[1]) ? rep.seq[0] : rep.seq[1];
        if (st == IRQF_LS_OK) {
            g_seq = seq > g_seq ? seq : g_seq;
            g_l.next_id = saved.next_id;   /* ids are not reused soon after a restart */
            if (boot != g_boot) {
                fprintf(stderr, "irqf-ledgerd: record is from another boot (%llu, now %llu): "
                                "no admission is restored\n",
                        (unsigned long long)boot, (unsigned long long)g_boot);
            } else {
                unsigned restored = 0u, dropped = 0u;
                for (int i = 0; i < IRQF_LEDGER_MAX_ENTRIES; i++) {
                    const irqf_ledger_entry_t *e = &saved.e[i];
                    if (!e->used) {
                        continue;
                    }
                    if (e->cpu >= g_l.ncpu || !pid_alive(e->owner_pid)) {
                        dropped++;           /* owner gone or CPU no longer served */
                        continue;
                    }
                    g_l.e[i] = *e;           /* keeps id, stretched tau and owner */
                    g_l.e[i].orphan = true;
                    restored++;
                    fprintf(stderr, "irqf-ledgerd: restored id=%u cpu=%u owner pid %d (orphan until re-claimed or owner exits)\n",
                            e->id, e->cpu, (int)e->owner_pid);
                }
                fprintf(stderr, "irqf-ledgerd: restored %u admission(s), dropped %u stale\n",
                        restored, dropped);
                for (uint32_t cpu = 0u; cpu < g_l.ncpu; cpu++) {
                    if (irqf_ledger_util_ppm(&g_l, cpu) > g_l.cap_ppm[cpu]) {
                        fprintf(stderr, "irqf-ledgerd: WARNING cpu%u restored load exceeds the cap "
                                        "(cap lowered?): no new admission fits\n", cpu);
                    }
                }
            }
        } else if (st != IRQF_LS_ABSENT) {
            fprintf(stderr, "irqf-ledgerd: no valid state record (%s): starting EMPTY; "
                            "running drivers keep their own budget until they re-admit\n",
                    irqf_lstore_st_name(st));
        }
        g_l.gen++;                           /* write the restored view (also proves the dir is writable) */
        if (persist() != 0) {
            return 1;
        }
    }
    dispatch_t *dpp = dispatch_create();
    if (dpp == NULL) {
        perror("dispatch_create");
        return 1;
    }
    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &g_cfuncs, _RESMGR_IO_NFUNCS, &g_iofuncs);
    g_iofuncs.read = io_read;
    g_iofuncs.write = io_write;
    g_iofuncs.read64 = io_read;      /* QNX 8: 64-bit size variants share the message layout */
    g_iofuncs.write64 = io_write;
    g_iofuncs.close_ocb = io_close_ocb;
    iofunc_attr_init(&g_attr, (mode_t)(S_IFCHR | (mode & 0777ul)), NULL, NULL);

    int id = resmgr_attach(dpp, &rattr, path, _FTYPE_ANY, 0, &g_cfuncs, &g_iofuncs, &g_attr);
    if (id == -1) {
        fprintf(stderr, "irqf-ledgerd: resmgr_attach(%s): %s\n", path, strerror(errno));
        return 1;
    }
    int ab = procmgr_ability(0,
        PROCMGR_ADN_ROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_SPAWN,
        PROCMGR_ADN_ROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_FORK,
        PROCMGR_ADN_ROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_PATHSPACE,
        PROCMGR_AID_EOL);
    fprintf(stderr, "irqf-ledgerd: serving %s ncpu=%ld cap_ppm=%lu mode=%03lo abilities %s\n",
            path, ncpu, cap, mode & 0777ul, ab == EOK ? "dropped" : "NOT dropped");
    /* RC1 least privilege: once the path is attached nothing root-only is needed.
     * Access control stays with the node's mode/owner (root, 0600 by default),
     * which iofunc checks against each client, not against this process. */
    if (uid > 0) {
        if (setgid((gid_t)gid) != 0 || setuid((uid_t)uid) != 0 || geteuid() == 0) {
            perror("irqf-ledgerd: setgid/setuid");
            return 1;
        }
        fprintf(stderr, "irqf-ledgerd: now uid %d gid %d\n", (int)getuid(), (int)getgid());
    }

    /* RC2: orphan sweep every second (a pulse to our own channel). */
    if (g_dir != NULL) {
        int code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_sweep, NULL);
        int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
        struct sigevent ev;
        timer_t tid;
        if (code == -1 || coid == -1) {
            perror("irqf-ledgerd: pulse_attach/message_connect");
            return 1;
        }
        SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, code, 0);
        struct itimerspec it;
        memset(&it, 0, sizeof it);
        it.it_value.tv_sec = 1;
        it.it_interval.tv_sec = 1;
        if (timer_create(CLOCK_MONOTONIC, &ev, &tid) != 0 || timer_settime(tid, 0, &it, NULL) != 0) {
            perror("irqf-ledgerd: sweep timer");
            return 1;
        }
    }

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    if (ctp == NULL) {
        perror("dispatch_context_alloc");
        return 1;
    }
    for (;;) {
        dispatch_context_t *n = dispatch_block(ctp);
        if (n == NULL) {
            if (errno == EINTR) {
                continue;
            }
            perror("dispatch_block");
            return 1;
        }
        ctp = n;
        (void)dispatch_handler(ctp);
    }
}
