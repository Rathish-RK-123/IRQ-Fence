/*
 * irqf_qnx_compat.h - QNX Neutrino API compatibility layer.
 *
 * Three separate questions (docs/QNX_API_COMPATIBILITY.md):
 *   1. compile time: which documented interfaces does the SDK we build against
 *      declare? -> IRQF_QNX_HAVE_* macros below, derived only from macros the
 *      SDK headers define (never from a version guess where a macro exists).
 *   2. run time: which of them may this process actually use on this target
 *      (abilities, services present)? -> irqf_qnx_caps_probe().
 *   3. policy: what does a component require? -> irqf_qnx_require(), which
 *      fails safely with a reason instead of starting half-working.
 *
 * Verified SDK/target: QNX 8.0.0 (_NTO_VERSION 800) only. Other releases are
 * refused at compile time unless IRQF_ALLOW_UNVERIFIED_QNX is defined, and
 * then reported as UNVERIFIED at run time.
 */
#ifndef IRQF_QNX_COMPAT_H
#define IRQF_QNX_COMPAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sched.h>
#include <stdio.h>
#include <sys/neutrino.h>
#include <sys/nto_version.h>
#include <sys/procmgr.h>
#include <time.h>

#ifndef _NTO_VERSION
#error "not a QNX Neutrino SDK: <sys/nto_version.h> did not define _NTO_VERSION"
#endif

#define IRQF_QNX_VERIFIED_VERSION 800   /* the only release IRQ-Fence was tested on */

#if _NTO_VERSION != IRQF_QNX_VERIFIED_VERSION && !defined(IRQF_ALLOW_UNVERIFIED_QNX)
#error "IRQ-Fence is verified on QNX 8.0.0 (_NTO_VERSION 800) only; define IRQF_ALLOW_UNVERIFIED_QNX to build for another release and validate it yourself"
#endif

/* ---- compile-time features (from SDK macros) ----------------------------- */
#if defined(_NTO_INTR_FLAGS_EXCLUSIVE)
# define IRQF_QNX_HAVE_INTR_EXCLUSIVE 1
#else
# define IRQF_QNX_HAVE_INTR_EXCLUSIVE 0
#endif
#if defined(_NTO_INTR_FLAGS_NO_UNMASK)
# define IRQF_QNX_HAVE_INTR_NO_UNMASK 1
#else
# define IRQF_QNX_HAVE_INTR_NO_UNMASK 0
#endif
#if defined(_NTO_INTR_FLAGS_TRK_MSK)
# define IRQF_QNX_HAVE_INTR_TRK_MSK 1
#else
# define IRQF_QNX_HAVE_INTR_TRK_MSK 0
#endif
#if defined(TIMER_PRECISE)
# define IRQF_QNX_HAVE_TIMER_PRECISE 1
#else
# define IRQF_QNX_HAVE_TIMER_PRECISE 0
#endif
#if defined(SCHED_SPORADIC)
# define IRQF_QNX_HAVE_SCHED_SPORADIC 1
#else
# define IRQF_QNX_HAVE_SCHED_SPORADIC 0
#endif
#if defined(_NTO_COF_REG_EVENTS)
# define IRQF_QNX_HAVE_REG_EVENTS 1      /* MsgRegisterEvent() for secure event delivery */
#else
# define IRQF_QNX_HAVE_REG_EVENTS 0
#endif
#if defined(PROCMGR_AID_INTERRUPT)
# define IRQF_QNX_HAVE_AID_INTERRUPT 1
#else
# define IRQF_QNX_HAVE_AID_INTERRUPT 0
#endif
#if defined(_NTO_CHF_PRIVATE)
# define IRQF_QNX_HAVE_CHF_PRIVATE 1
#else
# define IRQF_QNX_HAVE_CHF_PRIVATE 0
#endif

/* Required at compile time for the OWNED path (InterruptAttachEvent with an
 * exclusive, masked attach). Without EXCLUSIVE, IRQ-Fence could not guarantee
 * that it never shares a line another driver owns, so the attach is refused. */
#define IRQF_QNX_OWNED_SUPPORTED (IRQF_QNX_HAVE_INTR_EXCLUSIVE)

/* ---- run-time capabilities ----------------------------------------------- */
enum {
    IRQF_QCAP_CHANNEL      = 1u << 0,  /* ChannelCreate/ConnectAttach/pulses */
    IRQF_QCAP_TIMER        = 1u << 1,  /* timer_create(CLOCK_MONOTONIC) with a pulse */
    IRQF_QCAP_TIMER_PRECISE= 1u << 2,  /* TIMER_PRECISE accepted for this process */
    IRQF_QCAP_SHM          = 1u << 3,  /* shm_open/mmap */
    IRQF_QCAP_IO_PRIV      = 1u << 4,  /* ThreadCtl(_NTO_TCTL_IO) granted */
    IRQF_QCAP_NAME_SVC     = 1u << 5,  /* /dev/name/local exists (name_attach) */
    IRQF_QCAP_INTR_ATTACH  = 1u << 6,  /* compiled with exclusive InterruptAttachEvent */
    IRQF_QCAP_REG_EVENTS   = 1u << 7,  /* compiled with MsgRegisterEvent */
    IRQF_QCAP_ROOT         = 1u << 8   /* effective uid 0 (abilities default-granted) */
};

typedef struct {
    uint32_t compiled_version;      /* _NTO_VERSION of the SDK */
    bool     verified;              /* compiled_version == IRQF_QNX_VERIFIED_VERSION */
    char     sysname[32], release[32], version[64], machine[32];
    bool     runtime_matches;       /* uname release starts with the compiled major.minor */
    uint32_t caps;                  /* IRQF_QCAP_* */
    int      ncpu;
    uint64_t tick_ns;               /* ClockPeriod(CLOCK_REALTIME) */
} irqf_qnx_caps_t;

/* Never fails: what cannot be probed is reported absent. Side effects are
 * confined: the I/O-privilege probe runs in a short-lived thread, the shm and
 * timer probes are created and removed again. */
void irqf_qnx_caps_probe(irqf_qnx_caps_t *c);
void irqf_qnx_caps_print(const irqf_qnx_caps_t *c, FILE *out);

/* Components declare what they need (IRQF_QCAP_* mask). false + reason if a
 * required capability is missing: the caller must not start. */
bool irqf_qnx_require(const irqf_qnx_caps_t *c, uint32_t need, char *why, size_t n);

#define IRQF_QNEED_OWNED   (IRQF_QCAP_CHANNEL | IRQF_QCAP_TIMER | IRQF_QCAP_SHM | \
                            IRQF_QCAP_IO_PRIV | IRQF_QCAP_INTR_ATTACH)
#define IRQF_QNEED_SYNTH   (IRQF_QCAP_CHANNEL | IRQF_QCAP_TIMER | IRQF_QCAP_SHM)
#define IRQF_QNEED_SERVICE (IRQF_QCAP_CHANNEL | IRQF_QCAP_TIMER | IRQF_QCAP_NAME_SVC)

/* CLOCK_MONOTONIC in ns */
uint64_t irqf_qnx_now_ns(void);

#endif
