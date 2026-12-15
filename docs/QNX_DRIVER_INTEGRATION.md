# Integrating a QNX driver with IRQ-Fence

This is the contract between IRQ-Fence and a device driver. It covers two cases:
- **A. A driver that keeps its interrupt** (DRIVER_MANAGED or OBSERVED). It links `libirqf_client.a` and talks to `irqf-svcd`.
- **B. A new device governed directly by IRQ-Fence** (OWNED). You write an `irqf_dev_ops_t` device module and run it in the generic host.

Neither case changes anything in `core/` or `fw/`. Executable references:
- `examples/qnx/irqf_sample_driver/` for case A: an independent driver process that owns its interrupt, built from the public headers and `libirqf_client` only (`docs/REAL_DRIVER_INTEGRATION.md`; complete call reference: `docs/DRIVER_API_REFERENCE.md`);
- `fw/qnx/irqf_mock_driver.c` for case A (minimal, used by the in-process tests);
- `fw/qnx/irqf_host_mock.c` and `adapters/rpi4_pl011/irqf_host_pl011.c` for case B.

> **QNX does not offer a universal way to watch another driver's interrupts.** IRQ-Fence learns about a driver-owned interrupt only from what the driver reports. A driver that does not integrate is not governed, and IRQ-Fence never attaches to its vector to find out.

---

## A. Driver keeps its interrupt (client API)

Header: `include/irqf/irqf_client.h`. Types and constants: `include/irqf/irqf_api.h` (API version 2; a version-1 client is refused with `IRQF_E_VERSION`). Service: `irqf-svcd`, default name `irqf/svc`, which resolves to `/dev/name/local/irqf/svc`.

### A.1 Lifecycle

```c
irqf_client_t *c;
irqf_client_open(&c, NULL);                    /* name_open("irqf/svc") */

irqf_reg_req_t q = {0};
q.api_version = IRQF_API_VERSION;
strcpy(q.name, "disk0");                       /* [A-Za-z0-9_.-], < 32 chars, unique per service */
q.mode  = IRQF_MODE_DRIVER_MANAGED;
q.dcaps = IRQF_DCAP_MASK_LINE | IRQF_DCAP_SOURCE_CTL | IRQF_DCAP_PROBE |
          IRQF_DCAP_SVC_REPORT | IRQF_DCAP_ADMISSION | IRQF_DCAP_NOTIFY;
q.want_scaps = IRQF_SCAP_ADMISSION | IRQF_SCAP_QUARANTINE | IRQF_SCAP_LATCH;

/* REGISTER WITH THE LINE MASKED AND THE DEVICE'S CAUSES OFF */
irqf_reg_rep_t rep;
if (irqf_client_register(c, &q, &rep) != IRQF_OK) { /* see A.6 */ }
execute(rep.directives);                       /* normally SOURCE_ON | UNMASK; nothing if LATCHED */

struct sigevent ev;                            /* optional: asynchronous directives */
SIGEV_PULSE_INIT(&ev, my_coid, my_prio, MY_PULSE_IRQF, 0);
irqf_client_notify(c, rep.handle, &ev);        /* MsgRegisterEvent + register with the service */
```

Main loop of the driver's own interrupt thread:

```c
on interrupt event (attached with InterruptAttachEvent; the line arrives masked):
    d = irqf_client_event(c, h, &pending);     /* admission decision */
    execute(d);
on MY_PULSE_IRQF:
    while ((d = irqf_client_poll(c, h)) > 0) execute(d);
```

`execute(d)` carries out the directive bits **in this order**:

| Bit | Driver action | Report afterwards |
|---|---|---|
| `IRQF_D_MASK` | `InterruptMask()` on its own line | - |
| `IRQF_D_SOURCE_OFF` | disable the device's interrupt causes | - |
| `IRQF_D_PROBE` | check/reset the device | `irqf_client_probe_done(c, h, ok, &pending)` and execute its result |
| `IRQF_D_SERVICE` | **one** bounded service pass | `irqf_client_service_done(c, h, result, duration_ns, &pending)` and execute its result |
| `IRQF_D_SOURCE_ON` | re-enable the device's causes | - |
| `IRQF_D_UNMASK` | `InterruptUnmask()` exactly once | - |
| `IRQF_D_ADVISORY` | OBSERVED only: information, nothing to do | - |

`irqf_client_execute(c, h, d, &ops, dev, &stats)` (API 2) does all of this with the driver's own `irqf_drv_ops_t` operations: it runs the bits in order, measures and reports the service pass, reports PROBE results, reports failed operations (`irqf_client_directive_failed`) and follows the directive sets those reports return.

An event that returns no SERVICE bit means the pass is **held**: the line stays masked. A later directive set (UNMASK from the token timer, PROBE after back-off, ...) arrives through `poll` or the notify pulse. A polling driver gets it on its next poll.

At shutdown: `irqf_client_unregister()`, which persists strikes and the latch state, then `irqf_client_close()`.

### A.2 Capability negotiation

The driver declares what it can do (`dcaps`) and what it requires (`want_scaps`). The service replies with what it grants (`rep.mode`, `rep.dcaps`, `rep.scaps`). Rules, enforced in `irqf_reg_register()`:

1. An unknown bit in `dcaps`, `want_scaps` or `flags` → `IRQF_E_NOTSUP` / `IRQF_E_INVAL`.
2. `want_scaps` not offered by this service instance → `IRQF_E_NOTSUP`. Use `irqf_client_info()` to see what it offers. For example, CPU_BUDGET exists only with `-C`, and NOTIFY not with `-N`.
3. `IRQF_MODE_OWNED` → `IRQF_E_NOTSUP`. The service never takes over an interrupt.
4. DRIVER_MANAGED requires a way to contain (MASK_LINE or SOURCE_CTL) **and** SVC_REPORT **and** ADMISSION. Otherwise → `IRQF_E_NOTSUP`, or OBSERVED if `IRQF_RF_ALLOW_DEGRADE` is set; `rep.mode` tells which.
5. OBSERVED with ADMISSION or QUARANTINE in `want_scaps` → `IRQF_E_NOTSUP`. Enforcement was asked for but cannot be given.
6. Directives are filtered by `dcaps`. A driver without MASK_LINE never gets MASK/UNMASK. A driver without PROBE never gets PROBE: the service completes the probe itself as "ok", and the PROBING trial period (`probe_ns`) is the test.
7. Policy fields (`tau_ns`, `burst`, `k_defer`, `hold_window_ns`, `stuck_limit`, `max_strikes`, `backoff_*`, `probe_ns`): 0 means the framework default. Invalid combinations → `IRQF_E_INVAL`.

**Polling drivers** must set `hold_window_ns ≥ k_defer × poll period`. A held event is only released at the driver's next poll, so with the default 20 ms window a 10 ms poller can never collect `k_defer` = 8 holds in time. Its storm is then rate-limited but never quarantined; this was measured and the test was changed accordingly (`tests/qnx/test_qnx_fw.c`, `t_storm_heal_and_poll`).

### A.3 Ownership contract
- A registration belongs to the **connection** (server connection id) that created it. Only that connection may report, poll, unregister or register for notification; others get `IRQF_E_PERM`.
- Anyone may read telemetry (`tele`, `lookup`, `list`, `info`).
- `quarantine` and `recover` are allowed for the owner and for root (operator).
- A name held by a **live** owner cannot be registered again (`IRQF_E_EXIST`). After the owner disconnects, the registration stays (state DEAD, record kept). The next registration under the same name **adopts** it, with its strikes, crashes, latch and fault history — but only if it comes from the **same effective uid or root** (API 2; otherwise `IRQF_E_PERM`). The service takes pid and euid from `ConnectClientInfo()`, not from the message.
- Handles carry a generation and a per-start seed. A handle from before an unregister, an adoption or a service restart is stale (`IRQF_E_NOENT`).

### A.4 Concurrency contract
- One `irqf_client_t` may be shared by several threads. Each call is one synchronous `MsgSendv`, and the service serialises them.
- The directives of one registration must be executed by **one thread at a time**, normally the driver's interrupt thread. Running `poll` and `event` for the same handle in two threads in parallel is a contract violation.
- Every call is a bounded exchange with a local server: no call waits for another driver.
- The service runs one receive thread, so a request is handled at the priority QNX's priority inheritance gives it.

### A.5 Reporting
| Call | When | Effect |
|---|---|---|
| `irqf_client_event` | every interrupt event | event accounting, token bucket admission |
| `irqf_client_service_done(result, dur)` | after each SERVICE pass | service-time accounting (`svc_ns_max`, `over_cost` vs. the declared `cost_ns`); `IDLE` and `HAL_ERROR` feed stuck/HAL detection |
| `irqf_client_probe_done(ok)` | after PROBE | ok → trial (PROBING) → ARMED; fail → next strike |
| `irqf_client_fault(kind, latch)` | the driver detected a fault itself | strike (or immediate latch) with reason HAL/TIMEOUT/STORM |
| `irqf_client_health(h, code)` | state changes | DEGRADED recorded; FAILED is a fault notification |
| `irqf_client_tele` | any time | `irqf_reg_tele_t` snapshot |
| `irqf_client_heartbeat` (API 2) | at least once per `heartbeat_ns` | renews the liveness lease (any report renews it too) |
| `irqf_client_directive_failed(dirs, code)` (API 2) | an operation could not be carried out | MASK/SOURCE_OFF → LATCHED (containment impossible); PROBE → failed probe; SERVICE → HAL error |
| `irqf_client_history` (API 2) | any time | the registration's fault history (16 entries) |

A report without a matching directive (`service_done` with no SERVICE outstanding, `probe_done` with no PROBE outstanding) returns `IRQF_E_PROTO` and increments `proto_violations`. Eight consecutive violations quarantine the registration (reason `contract`). A report that arrives after its directive timed out is accepted and counted in `late_reports`.

### A.6 Error contract and safe failure
| Return | Meaning | Required driver behaviour |
|---|---|---|
| `IRQF_E_UNAVAIL` | service not running or connection lost | fall back to its own safety case (keep masked, or run ungoverned with its own limits); may retry `open` later |
| `IRQF_E_NOTSUP` | capability or mode refused | do not pretend to be governed |
| `IRQF_E_VERSION` | API mismatch | do not register |
| `IRQF_E_BUDGET` | per-CPU budget refused (I2) | do not enable the device |
| `IRQF_E_EXIST` / `IRQF_E_NOSPC` | name taken / table full (32) | configuration error |
| `IRQF_E_PERM` / `IRQF_E_NOENT` / `IRQF_E_STATE` / `IRQF_E_PROTO` | caller, handle, state or sequence error | bug in the driver or operator action |

### A.7 What a death means
If the driver process dies, the service receives `_PULSE_CODE_DISCONNECT` and marks the registration's health DEAD. A death while a SERVICE or PROBE directive was outstanding is **device evidence** (RC2 invariant I1): `crashes++`, and `crash_limit` (3) such deaths latch the registration. The next registration under that name starts LATCHED. A death while idle is not evidence. Measured: `death evidence: crashes=3 state=LATCHED` in `evidence/framework/framework_validation.txt`. API 2 records the two cases apart in the fault history (`DRIVER_CRASH` / `DISCONNECT`); on real hardware: `evidence/driver_integration/` H5.

### A.7a Liveness (API 2)
With `IRQF_SCAP_HEALTH` the driver may ask for a heartbeat lease (`heartbeat_ns`, needs `IRQF_DCAP_HEARTBEAT`) and a service timeout (`svc_timeout_ns`). A missed lease quarantines the registration (reason `heartbeat`, one strike per episode); a SERVICE directive outstanding longer than the timeout quarantines it (reason `svc-timeout`); a PROBE that times out is a failed probe. Send the heartbeat from the thread that services the device: the service can only see messages, so a heartbeat from another thread hides a hung interrupt thread. The service does not detect kernel or driver hangs by any other means.

### A.8 OBSERVED mode
The driver services on its own authority and reports `event` and `service_done`. IRQ-Fence runs the same token-bucket detector and FSM bookkeeping and returns `IRQF_D_ADVISORY | MASK | SOURCE_OFF` when it would have quarantined. **Nothing is enforced.** The states shown (QUARANTINED, LATCHED) are advisory. Use OBSERVED for accounting and storm visibility where a driver cannot accept directives.

---

## B. New device, IRQ-Fence owns the interrupt (OWNED)

Use this only for a vector that **no other driver owns**. Write a device module:

```c
static void my_source_off(void *ctx);   /* disable every interrupt cause of the device */
static void my_source_on(void *ctx);    /* enable the causes you service */
static bool my_probe(void *ctx);        /* reset + plausibility check; true = healthy */
static irqf_svc_t my_service(void *ctx);/* ONE bounded pass: IRQF_SVC_PRODUCTIVE / IDLE / HAL_ERROR */
static const irqf_dev_ops_t my_ops = { "mydev", my_source_off, my_source_on, my_probe, my_service };
```

Then copy `adapters/rpi4_pl011/irqf_host_pl011.c`, which is about 200 lines:
1. parse the device's own options (no defaults for base address or vector);
2. `irqf_qnx_require(IRQF_QNEED_OWNED)`;
3. `irqf_host_init()`;
4. map the device;
5. `source_off`;
6. `irqf_qnx_line_attach(vector)` (exclusive; `EBUSY` = owned by someone else: exit);
7. `irqf_host_run(&h, &irqf_qnx_line_ops, &line, &my_ops, dev)`.

The host provides the rest: the pulse loop, SCHED_FIFO, token timer, 50 ms sentinel, record + mirror, telemetry, phase byte, heartbeat for the guard, and operator signals (SIGHUP = reset, SIGUSR1 = recover, SIGTERM/SIGINT = stop).

Rules for device modules:
- `service` must be **bounded**. It may never loop until the device is idle: a stuck cause would make that unbounded, which is the very failure IRQ-Fence exists for.
- `source_off` must work in any device state. It is also the quiesce on stop.
- `probe` runs with the line masked and the causes off.
- Hardware access stays in the module. `core/` and `fw/` never touch registers.

Run it under the unchanged guard to get crash/hang evidence: `irqf-guard -n /irqf.x -m rec -- irqf-host-mydev ...`.

---

## C. What stays with the driver or BSP

IRQ-Fence decides **when** to mask, disable causes, probe or latch. The following stay with the QNX driver and BSP, because only they know the hardware:
- which vector belongs to which device (interrupt routing, GIC/APIC configuration, BSP startup);
- register layouts, cause clearing, FIFO handling, DMA and the actual service routine;
- clocks, pin muxing and power;
- what "probe" or "reset" means for the device;
- the decision whether a device may run ungoverned when the service is unavailable (A.6).

---

## D. When IRQ-Fence is unavailable: the driver's fail policy

The service can be missing at start, killed, or restarting. The driver detects this through `IRQF_E_UNAVAIL` or a disconnect pulse. IRQ-Fence cannot make the safety decision for the device. The driver chooses one policy, states it in its own safety case, and the library reports which one it chose. The sample driver implements both policies (`-F safe|ungoverned`) and is tested in `irqf-test-rdi` T25:

| Policy | While unregistered | When the service comes back | Use when |
|---|---|---|---|
| `safe` (default) | mask the line and switch the device's interrupt source off. The sample refuses to *start* without the service (exit 3) | reconnect, register (a restored latch is honoured), then unmask only on `IRQF_D_UNMASK` | the device must never run unsupervised (a storm could starve the system) |
| `ungoverned` | normal operation, with a local budget: at most `-L n` services per 10 ms tick. Interrupts beyond the budget stay masked until the next tick. There is **no** quarantine, latch or probe (L-69) | hand over: mask and switch the source off, register, then follow the service's directives. If registration is refused, the driver returns to ungoverned operation | the device must keep working, and an unsupervised storm is tolerable at the budget |

Measured (T25): an ungoverned driver started without the service serviced 167 interrupts in 1 s. Under a synthetic storm it stayed within its budget: 207 services against a bound of 212, with 52 held. When the service started, the driver registered and was governed again.

## E. Who does what (mode × component)

| Operation | OWNED (`irqf-host-*`) | DRIVER_MANAGED (client API) | OBSERVED |
|---|---|---|---|
| attach the interrupt (`InterruptAttachEvent`) | IRQ-Fence host (exclusive) | **driver** | driver |
| mask / unmask the line | host | **driver**, on `IRQF_D_MASK` / `IRQF_D_UNMASK` | driver, on its own authority |
| switch the device's interrupt causes off / on | device module (`source_off/on`) | **driver**, on `IRQF_D_SOURCE_OFF/ON` | driver |
| one bounded service pass | device module | driver, on `IRQF_D_SERVICE` | driver |
| probe / reset | device module | driver, on `IRQF_D_PROBE` | driver |
| detect a storm (token bucket, defer limit) | core, in the host | core, in `irqf-svcd` | core, in `irqf-svcd` (advice only) |
| decide quarantine, backoff, latch | core | `irqf-svcd` | `irqf-svcd` (advice only: `IRQF_D_ADVISORY`) |
| persist the fault record | host (record + mirror) | `irqf-svcd` (record + state index) | `irqf-svcd` |
| detect a hang | guard (phase byte, heartbeat) | `irqf-svcd` lease + service timeout (L-57) | — |
| interrupt routing, clocks, pins, power | BSP | BSP | BSP |

**A directive that fails is never containment.** If the driver cannot carry out `MASK` or `SOURCE_OFF`, it must report the failure with `irqf_client_directive_failed()`. The service then records the failure (`directive_failures`) and latches the registration (reason `directive-failed`). It does not count the line as contained. In OBSERVED mode nothing is enforced, so no OBSERVED state is ever reported as containment (T21).

## F. Third-party drivers

**Status: PENDING.** No third-party or production QNX driver source was available to this project. No such driver was modified or tested, and none is claimed.

To integrate a third-party driver:
- **Inputs.** Use the public headers (`include/irqf/irqf_api.h`, `irqf_client.h`) and `libirqf_client` (`.a`, or `.so.2`) from the deployment package. Nothing else from the source tree is needed (`package_install_test.sh` builds the sample this way).
- **Placement.** The calls go into the driver's own interrupt thread, following the A.1 lifecycle. The driver keeps its interrupt; IRQ-Fence never attaches a vector owned by another driver.
- **Normal operation without IRQ-Fence.** Choose the D policy. With `ungoverned`, the device works exactly as before, plus a local budget, whenever the service is absent or registration fails. That covers `IRQF_E_UNAVAIL`, `IRQF_E_VERSION`, `IRQF_E_NOSPC` and `IRQF_E_NOTSUP`. **A failed registration must never stop a device whose safety case requires it to run.**
- **Validation.** Before the driver is claimed as integrated, run `irqf-test-rdi`-style fault injection on the product's hardware: storm, crash in SERVICE/PROBE, service kill, and directive failure.