/*
 * irqf_api.h - IRQ-Fence framework: public, portable types of the driver
 * integration API (API version 1).
 *
 * Pure C11. No QNX, BSP or hardware dependency: the same definitions are used
 * by the portable registry (core/irqf_registry.c), by the QNX integration
 * service (fw/qnx/irqf_svc_server.c), by the client library a QNX driver links
 * (fw/client/irqf_client.c) and by host-side tests.
 *
 * Integration modes (docs/QNX_DRIVER_INTEGRATION.md):
 *   OWNED           IRQ-Fence itself attaches the interrupt (fw/qnx/irqf_host.c)
 *                   and drives a device through irqf_dev_ops_t. Never used for a
 *                   line that another driver owns: the attach is exclusive and
 *                   fails if the line is taken.
 *   DRIVER_MANAGED  an existing QNX driver keeps ownership of its interrupt and
 *                   its registers. It reports events and service passes to the
 *                   integration service and carries out the directives it gets
 *                   back (mask, source off, probe, ...). IRQ-Fence decides,
 *                   the driver acts.
 *   OBSERVED        the driver only reports; IRQ-Fence accounts, detects storms
 *                   and raises advisory faults but enforces nothing.
 */
#ifndef IRQF_API_H
#define IRQF_API_H

#include <stdint.h>

#define IRQF_API_VERSION    1u
#define IRQF_NAME_MAX       32u   /* registration name incl. NUL: [A-Za-z0-9_.-] */
#define IRQF_REG_MAX        32u   /* registrations per integration service */

typedef enum {
    IRQF_MODE_OWNED          = 1,
    IRQF_MODE_DRIVER_MANAGED = 2,
    IRQF_MODE_OBSERVED       = 3
} irqf_mode_t;

/* ---- driver capabilities: what the registering driver can do ----------- */
#define IRQF_DCAP_MASK_LINE   (1u << 0) /* owns its interrupt; can InterruptMask/Unmask it */
#define IRQF_DCAP_SOURCE_CTL  (1u << 1) /* can switch the device's interrupt causes off/on */
#define IRQF_DCAP_PROBE       (1u << 2) /* can probe/reset the device and report the result */
#define IRQF_DCAP_SVC_REPORT  (1u << 3) /* reports every service pass (outcome, duration) */
#define IRQF_DCAP_ADMISSION   (1u << 4) /* waits for a SERVICE directive before servicing */
#define IRQF_DCAP_NOTIFY      (1u << 5) /* accepts asynchronous directives (registered event) */
#define IRQF_DCAP_KNOWN       0x3Fu

/* ---- service capabilities: what the integration service offers --------- */
#define IRQF_SCAP_ACCOUNTING  (1u << 0) /* event, pass and service-time accounting */
#define IRQF_SCAP_ADMISSION   (1u << 1) /* token-bucket admission of service passes */
#define IRQF_SCAP_QUARANTINE  (1u << 2) /* quarantine, backoff, probe, recovery */
#define IRQF_SCAP_LATCH       (1u << 3) /* persistent CRC-protected fault record */
#define IRQF_SCAP_TELEMETRY   (1u << 4) /* snapshot + seqlock shared-memory block */
#define IRQF_SCAP_NOTIFY      (1u << 5) /* asynchronous directive delivery */
#define IRQF_SCAP_CPU_BUDGET  (1u << 6) /* per-CPU utilisation admission (ledger) */
#define IRQF_SCAP_KNOWN       0x7Fu

/* ---- registration flags -------------------------------------------------- */
#define IRQF_RF_ALLOW_DEGRADE (1u << 0) /* accept OBSERVED if DRIVER_MANAGED is not possible */
#define IRQF_RF_KNOWN         0x1u

/* ---- directives: what the driver must do, in this bit order ------------ */
#define IRQF_D_MASK        (1u << 0) /* mask your interrupt line */
#define IRQF_D_SOURCE_OFF  (1u << 1) /* switch the device's interrupt causes off */
#define IRQF_D_PROBE       (1u << 2) /* probe/reset the device, then report probe_done */
#define IRQF_D_SERVICE     (1u << 3) /* one service pass is granted; report service_done */
#define IRQF_D_SOURCE_ON   (1u << 4) /* switch the device's interrupt causes on */
#define IRQF_D_UNMASK      (1u << 5) /* unmask your interrupt line (exactly once) */
#define IRQF_D_ADVISORY    (1u << 15)/* OBSERVED mode: information only, nothing enforced */

/* ---- service-pass outcome (same values as irqf_svc_t in core/irqf_fsm.h) - */
#define IRQF_SVC_RES_PRODUCTIVE 0u
#define IRQF_SVC_RES_IDLE       1u
#define IRQF_SVC_RES_HAL_ERROR  2u

/* ---- driver-reported health ----------------------------------------------- */
typedef enum {
    IRQF_HEALTH_OK       = 0,
    IRQF_HEALTH_DEGRADED = 1,   /* recorded, no action */
    IRQF_HEALTH_FAILED   = 2,   /* treated as a fault notification (quarantine) */
    IRQF_HEALTH_DEAD     = 3    /* set by the service: the owner disconnected */
} irqf_health_t;

/* ---- fault kinds a driver may notify ------------------------------------- */
typedef enum {
    IRQF_FAULT_HAL       = 1,   /* impossible register value / device error */
    IRQF_FAULT_TIMEOUT   = 2,   /* device did not respond */
    IRQF_FAULT_STORM     = 3,   /* the driver itself detected an interrupt storm */
    IRQF_FAULT_OPERATOR  = 4    /* operator request (quarantine) */
} irqf_fault_t;

/* ---- error codes (negative return values) -------------------------------- */
#define IRQF_OK            0
#define IRQF_E_INVAL     (-1)   /* malformed request or argument */
#define IRQF_E_NOTSUP    (-2)   /* a requested capability or mode is not supported */
#define IRQF_E_NOSPC     (-3)   /* registration table full */
#define IRQF_E_EXIST     (-4)   /* name already registered by a live owner */
#define IRQF_E_NOENT     (-5)   /* unknown or stale handle / name */
#define IRQF_E_PERM      (-6)   /* caller does not own the registration */
#define IRQF_E_BUDGET    (-7)   /* per-CPU budget admission refused */
#define IRQF_E_STATE     (-8)   /* request not valid in the current state */
#define IRQF_E_PROTO     (-9)   /* report out of sequence (no matching directive) */
#define IRQF_E_UNAVAIL   (-10)  /* the integration service or an OS facility is unavailable */
#define IRQF_E_VERSION   (-11)  /* API version mismatch */

/* ---- registration request ---------------------------------------------- */
typedef struct {
    uint32_t api_version;          /* IRQF_API_VERSION */
    char     name[IRQF_NAME_MAX];
    uint32_t mode;                 /* irqf_mode_t: DRIVER_MANAGED or OBSERVED */
    uint32_t dcaps;                /* IRQF_DCAP_* the driver implements */
    uint32_t want_scaps;           /* IRQF_SCAP_* the driver requires */
    uint32_t flags;                /* IRQF_RF_* */
    /* per-CPU budget (only with IRQF_SCAP_CPU_BUDGET) */
    uint32_t cpu;
    uint32_t cls;                  /* 0 = A (never stretched), 1 = B, 2 = C */
    uint64_t cost_ns;              /* worst-case cost of one pass incl. overhead */
    /* policy overrides; 0 = framework default (core/irqf_fsm.c) */
    uint64_t tau_ns;
    uint32_t burst;
    uint32_t k_defer;
    uint64_t hold_window_ns;
    uint32_t stuck_limit;
    uint32_t max_strikes;
    uint64_t backoff_min_ns;
    uint64_t backoff_max_ns;
    uint64_t probe_ns;
} irqf_reg_req_t;

typedef struct {
    int32_t  status;               /* IRQF_OK or IRQF_E_* */
    uint32_t handle;               /* opaque, includes a generation */
    uint32_t mode;                 /* granted mode (OBSERVED if degraded) */
    uint32_t dcaps;                /* driver capabilities the service will use */
    uint32_t scaps;                /* service capabilities granted */
    uint32_t state;                /* irqf_state_t at registration (LATCHED if a latch record exists) */
    uint32_t directives;           /* first directives (e.g. SOURCE_ON | UNMASK) */
    uint32_t reason;               /* irqf_reason_t of a restored latch */
} irqf_reg_rep_t;

/* ---- telemetry snapshot of one registration ----------------------------- */
typedef struct {
    char     name[IRQF_NAME_MAX];
    uint32_t handle;
    uint32_t mode;
    uint32_t state;                /* irqf_state_t */
    uint32_t reason;               /* irqf_reason_t of the last quarantine/latch */
    uint32_t strikes;
    uint32_t crashes;
    uint32_t health;               /* irqf_health_t */
    uint32_t health_code;          /* driver-defined detail */
    uint32_t dcaps, scaps;
    uint32_t pending;              /* queued asynchronous directive sets */
    uint64_t events;               /* interrupt events reported */
    uint64_t passes;               /* service passes granted */
    uint64_t holds;                /* events held for lack of a token */
    uint64_t quarantines;
    uint64_t probes;
    uint64_t svc_reports;          /* service_done reports */
    uint64_t svc_ns_total;
    uint64_t svc_ns_max;
    uint64_t over_cost;            /* passes longer than the declared cost_ns */
    uint64_t proto_violations;     /* reports with no matching directive */
    uint64_t unadmitted;           /* OBSERVED: events beyond the token budget */
    uint64_t faults;               /* fault notifications received */
    uint64_t dropped;              /* asynchronous directive sets that overflowed */
    uint64_t t_ns;                 /* snapshot time */
} irqf_reg_tele_t;

/* ---- service description ------------------------------------------------- */
typedef struct {
    uint32_t api_version;
    uint32_t scaps;                /* capabilities this service instance offers */
    uint32_t reg_max;
    uint32_t reg_used;
    uint32_t os_version;           /* QNX: _NTO_VERSION the service was built for; 0 elsewhere */
    uint32_t sentinel_ms;
} irqf_svc_info_t;

#endif
