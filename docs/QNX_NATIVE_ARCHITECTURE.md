# IRQ-Fence: QNX-native, hardware-independent architecture

Branch `feature/qnx-native-independent`. This document describes the framework that grew out of RC2 (build 29). RC2 is unchanged on `main` and is the release that was verified on hardware.

## 1. What changed and why

RC2 was one QNX driver (`devc-irqf`) for one device: the PL011 UART2 of a Raspberry Pi 4. The governance policy was already portable C11 (token bucket, six-state FSM, fault record, telemetry, ledger). Only the executor around it was device-specific: the event loop, the attach, the register accesses and the base address.

The framework separates three things RC2 had combined:

| Concern | RC2 | Framework |
|---|---|---|
| Policy (when to mask, quarantine, probe, latch) | `core/`, already portable | unchanged, plus `irqf_fsm_on_fault()` / `irqf_fsm_on_recover()` |
| Execution of the policy | inside `qnx/irqf_drv.c` | portable executor `core/irqf_gov.c` (owned lines) and portable registry `core/irqf_registry.c` (lines owned by other drivers) |
| OS mechanisms | PL011-specific QNX code | generic QNX layer `fw/qnx/` (compat, line, host, service) |
| Hardware access | `uart/pl011.c`, `qnx/irqf_drv.c` | optional adapter `adapters/rpi4_pl011/`, behind `irqf_dev_ops_t` |

A new device is added by writing a device module: five functions in `irqf_dev_ops_t`, or the client protocol for an existing driver. Nothing in `core/` or `fw/` changes.

## 2. Layers

```
 +--------------------------------------------------------------------------+
 | D  device / driver interfaces                                            |
 |    irqf_dev_ops_t (OWNED)   |   client API include/irqf/irqf_client.h    |
 |    adapters/mock (software) |   (DRIVER_MANAGED / OBSERVED drivers)      |
 |    adapters/rpi4_pl011 (reference hardware, optional)                    |
 +--------------------------------------------------------------------------+
 | C  QNX service integration                                               |
 |    fw/qnx/irqf_host.c        generic OWNED host (one line, one device)   |
 |    fw/qnx/irqf_svc_server.c  irqf-svcd: registry over message passing    |
 |    fw/client/irqf_client.c   driver-side library                         |
 +--------------------------------------------------------------------------+
 | B  QNX OS integration (documented Neutrino APIs only)                    |
 |    fw/qnx/irqf_qnx_compat.c  compile-time features, run-time caps        |
 |    fw/qnx/irqf_qnx_line.c    kernel line (exclusive) / synthetic line    |
 |    telemetry/irqf_mirror.c, ledger/irqf_ledger_store.c (POSIX files)     |
 +--------------------------------------------------------------------------+
 | A  portable governance core (ISO C11, no OS calls)                       |
 |    irqf_bucket  irqf_fsm  irqf_gov  irqf_registry  irqf_config           |
 |    irqf_record  irqf_tele  irqf_ledger  irqf_ledger_proto  irqf_sup_fsm  |
 |    irqf_stats  irqf_ring                                                 |
 +--------------------------------------------------------------------------+
```

**Layer A** compiles with `-std=c11 -pedantic-errors` and without `_QNX_SOURCE`. `build/build_portable.sh` enforces this by auditing that only ISO C headers are included. Time, persistence, notification and every hardware operation come in through function tables:

| Table | Defined in | Supplied by |
|---|---|---|
| `irqf_line_ops_t {mask, unmask, detach}` | `core/irqf_gov.h` | `fw/qnx/irqf_qnx_line.c` (kernel line or synthetic line), test fakes |
| `irqf_dev_ops_t {name, source_off, source_on, probe, service}` | `core/irqf_gov.h` | device modules: `adapters/mock`, `adapters/rpi4_pl011` |
| `irqf_env_ops_t {now, arm, disarm, save, phase}` | `core/irqf_gov.h` | `fw/qnx/irqf_host.c`, test fakes |
| `irqf_reg_env_t {load, save, notify}` | `core/irqf_registry.h` | `fw/qnx/irqf_svc_server.c`, test fakes |

`irqf_gov_start()` refuses a table with a missing entry (only `env->phase` is optional). A device that cannot probe is refused; the framework never skips the probe silently.

**Layer B** uses only documented QNX Neutrino interfaces (list in section 5). `irqf_qnx_compat` decides at compile time what the SDK declares. At run time it decides what this process may use. Components declare their needs (`IRQF_QNEED_OWNED`, `_SYNTH`, `_SERVICE`) and refuse to start with a reason if a need is not met.

**Layer C** has two hosts for the two ownership cases (section 3), plus the client library.

**Layer D** is where hardware lives. The generic build contains only `adapters/mock`, a software device with no hardware access.

## 3. Interrupt ownership: three modes

QNX has no universal interface for observing another driver's interrupt activity. A process can attach to a vector itself, or it learns nothing about that vector. IRQ-Fence therefore never infers activity it cannot see, and it never attaches to a line another driver owns. Each integration states which case applies:

| Mode | Who attaches the interrupt | Who touches the device | What IRQ-Fence does | Process |
|---|---|---|---|---|
| **OWNED** | IRQ-Fence (`InterruptAttachEvent`, exclusive, masked) | an `irqf_dev_ops_t` module inside the host | full governance, executed directly | `irqf-host-*` (one per line) |
| **DRIVER_MANAGED** | the existing driver (unchanged ownership) | the existing driver | decides; returns **directives** (MASK, SOURCE_OFF, PROBE, SERVICE, SOURCE_ON, UNMASK) that the driver carries out | `irqf-svcd` + the driver linking `libirqf_client` |
| **OBSERVED** | the existing driver | the existing driver | accounting, storm detection, **advisory** faults only; nothing enforced | `irqf-svcd` + the driver |

Safety rules that hold in every mode:
- **OWNED is exclusive.** The attach uses `_NTO_INTR_FLAGS_EXCLUSIVE`, so the kernel refuses it (`EBUSY`) if any other process has the vector. Measured on the Pi: the generic host was refused while `devc-irqf` held vector 153, and the reverse also held. See `evidence/framework/host_pl011_hw.txt`, G4.
- **The service never owns anything.** `irqf-svcd` maps no device memory, attaches no interrupt, and refuses an OWNED registration with `IRQF_E_NOTSUP`.
- **No pretending.** A driver that registers as DRIVER_MANAGED without the capabilities needed to contain a storm is refused. It needs (MASK_LINE or SOURCE_CTL) plus SVC_REPORT plus ADMISSION. The exception is a driver that sets `IRQF_RF_ALLOW_DEGRADE`; it is then granted OBSERVED and told so in the reply.

## 4. Preserved mechanisms

| Mechanism | Source | Status in the framework |
|---|---|---|
| Token bucket (τ = 250 µs, B = 4) | `core/irqf_bucket.c` | unchanged; per line (OWNED) and per registration (DRIVER_MANAGED, OBSERVED) |
| Six-state FSM ARMED/DEFERRED/QUARANTINED/PROBING/LATCHED/STOPPING | `core/irqf_fsm.c` | existing transitions unchanged (395 RC2 unit tests pass). Two entry points added: `on_fault` (driver/operator fault notification, optional immediate latch) and `on_recover` (operator recovery request) |
| Quarantine and exponential back-off (100 ms → 5 s), probe, 5 strikes → LATCHED | `core/irqf_fsm.c` | unchanged; policy values per registration (`irqf_reg_req_t`) or per host (`-f` config) |
| CRC-16 two-copy 32-byte fault record, disk mirror (tmp + fsync + rename) | `telemetry/irqf_record.c`, `irqf_mirror.c` | unchanged. OWNED: shm + mirror as in RC2. Service: one mirror file per registration in `-s state_dir` |
| Seqlock telemetry block in shared memory | `telemetry/irqf_tele.c` | unchanged (OWNED host publishes it; `irqf-tele` reads it) |
| Guard (phase byte, crash/hang evidence) and supervisor | `guard/`, `supervisor/` | unchanged binaries supervise the generic host (H6 in `evidence/framework/framework_validation.txt`) |
| Driver death while servicing = device evidence (I1) | guard (OWNED); `irqf_reg_owner_gone()` (service) | in the service: a disconnect while a SERVICE or PROBE directive is outstanding counts as a crash; 3 → LATCHED |
| Per-CPU admission ledger | `ledger/irqf_ledger.c`, `irqf_ledgerd` | unchanged daemon; the service embeds the same ledger core for `IRQF_SCAP_CPU_BUDGET` |
| Recovery and latching | FSM + record | LATCHED survives restarts (record), corrupt record → LATCHED (fail-safe), operator recovery: SIGHUP/SIGUSR1 (host) or `irqf-svcctl recover` (service, root) |

## 5. QNX interfaces used

All are documented QNX Neutrino 8.0 interfaces. The SDK that the framework was compiled and tested against is QNX 8.0.0 (see `SUPPORTED_QNX_VERSIONS.md`).

| Purpose | Interfaces | Where |
|---|---|---|
| Interrupt attach/mask/unmask/detach (OWNED only) | `InterruptAttachEvent` with `_NTO_INTR_FLAGS_EXCLUSIVE \| _NTO_INTR_FLAGS_TRK_MSK \| _NTO_INTR_FLAGS_NO_UNMASK`, `InterruptMask`, `InterruptUnmask`, `InterruptDetach` | `fw/qnx/irqf_qnx_line.c` |
| I/O privilege for interrupt calls / device memory (OWNED only) | `ThreadCtl(_NTO_TCTL_IO)` | host, adapter |
| Event delivery | pulses: `ChannelCreate(_NTO_CHF_PRIVATE)`, `ConnectAttach(_NTO_SIDE_CHANNEL)`, `SIGEV_PULSE_INIT`, `MsgSendPulse` | host, line, service |
| Message passing | `name_attach`, `name_open`, `name_close`, `name_detach`, `MsgReceive`, `MsgSendv`, `MsgReply`, `MsgReplyv`, `MsgError`, `ConnectClientInfo`, `_PULSE_CODE_DISCONNECT` | service, client |
| Secure asynchronous notification | `MsgRegisterEvent` (client), `MsgDeliverEvent` (service) | client, service |
| Timers | `timer_create(CLOCK_MONOTONIC)` with a pulse, `TIMER_PRECISE`, `timer_settime`, `timer_delete`, `ClockPeriod` (read only) | host, service, compat |
| Scheduling | `pthread_setschedparam(SCHED_FIFO)` | host |
| Signals | `pthread_sigmask`, `sigwait` in a dedicated thread (TERM/INT → stop, HUP → reset, USR1 → recover) | host |
| Shared memory | `shm_open`, `mmap` | host (record + telemetry), compat probe |
| Persistence | POSIX `open`, `write`, `fsync`, `rename` | `telemetry/irqf_mirror.c` |
| Supervision | `posix_spawn`, `waitpid` (guard/supervisor, unchanged) | `guard/`, `supervisor/` |
| Resource manager | `/dev/irqf/ledger` (`irqf_ledgerd`, unchanged RC2) | `qnx/irqf_ledgerd.c` |
| Device memory (Pi adapter only) | `mmap_device_memory` | `adapters/rpi4_pl011/irqf_host_pl011.c`, `sample_backend_pl011.c` |
| Caller identity (API 2) | `ConnectClientInfo` → pid, effective uid of the registering process | service |
| Sample driver (outside the framework) | `dispatch_create`, `resmgr_attach`, `iofunc_*`, `resmgr_msgread`; its own `InterruptAttachEvent` in its backend | `examples/qnx/irqf_sample_driver/` |

Interfaces that are **not** used, with the reason:
- **HAM:** not present on the target image. The guard and supervisor are the supervision mechanism.
- **io-char:** no io-char library or headers on the image.
- **InterruptHookTrace / tracelogger decoding:** there is no decoder on the image, so kernel interrupt-entry latency is not measured.
- **Any mechanism to observe interrupts of a vector another process owns:** no such documented interface exists. Activity of a driver-owned line is known only from what the driver reports.

## 6. Processes and binaries of the generic build

| Binary | Role | Privilege |
|---|---|---|
| `irqf-svcd` | integration service (registry over message passing), `/dev/name/local/<name>` | PATHSPACE for `name_attach` (root by default). Owns no interrupt |
| `irqf-svcctl` | operator/diagnostic client: info, list, tele, history, quarantine, recover | none to read; root to quarantine or recover someone else's registration |
| `irqf-sample-driver` | independent sample driver (public API only), synthetic event source; with the Pi adapter also `irqf-sample-driver-pl011` (real line) | root (resource manager; hardware backend: I/O privilege) |
| `libirqf_client.so.2` | shared client library (soname `libirqf_client.so.2`) | n/a |
| `irqf-test-rdi` | real-driver integration suite (service + driver processes) | root |
| `irqf-host-mock` | generic OWNED host + software device on a synthetic line | none (no I/O privilege needed) |
| `irqf-mockdrv` | mock DRIVER_MANAGED/OBSERVED driver (reference client) | none |
| `irqf-caps` | capability report and requirement check | none |
| `irqf-guard`, `irqf-supervisor`, `irqf-ledgerd`, `irqf-tele`, `irqf-sigdfl`, `irqf-timing` | RC2 supervision, ledger and diagnostics (unchanged sources) | as in RC2 |
| `libirqf_core.a`, `libirqf_qnx.a`, `libirqf_client.a` | libraries | n/a |
| `irqf-test-fw`, `irqf-test-qnx` | test suites | `irqf-test-qnx` runs as root (name service) |

The Raspberry Pi 4 reference adapter builds separately (`adapters/rpi4_pl011/build/build_rpi4.sh`). It produces `irqf-host-pl011`, the generic host plus the PL011 device module, and the unchanged RC2 binary set.

## 7. Threads and concurrency

- **Host (OWNED):** one governor thread at SCHED_FIFO receives every pulse (IRQ, token timer, sentinel, STOP, RESET, RECOVER) on a private channel, so every governor call is serialised. A separate signal thread turns signals into pulses; it never touches governor state. The synthetic line serialises its own state with a mutex.
- **Service:** one receive thread. The registry is not thread-safe by contract and is only called from that thread. A fault record is written (with fsync) inside that thread before the directive is sent, which stalls every other driver for the write time: up to 231 ms on the Pi's SD card (L-68, `PERFORMANCE_METHODOLOGY.md`). The service times every message (ring of 65 536) and prints min/p50/p95/p99/max, CPU time and write statistics when it stops. Clients may share one connection between threads (each call is one synchronous `MsgSendv`). Directives of one registration must be executed by one thread at a time.
- **Portable core:** no globals, no locks. The mock device uses C11 atomics because its assert callback can run in another thread. The telemetry seqlock and ring are the RC2 implementations (stress-tested in `irqf-test-core`).

## 8. Failure behaviour

| Failure | Behaviour |
|---|---|
| A needed QNX capability is missing (e.g. no I/O privilege, no `/dev/name/local`) | the component refuses to start and names the missing capability (`irqf_qnx_require`) |
| The SDK is not QNX 8.0.0 | compile error unless `IRQF_ALLOW_UNVERIFIED_QNX` is defined; then reported "UNVERIFIED" at run time |
| Vector owned by another driver | `InterruptAttachEvent` fails with `EBUSY`; the host exits and does not retry |
| Driver requests unsupported capabilities | `IRQF_E_NOTSUP`, unless it accepts degradation to OBSERVED |
| Service unavailable | client calls return `IRQF_E_UNAVAIL`; the driver applies its own safe behaviour (contract in `QNX_DRIVER_INTEGRATION.md`) |
| Driver dies holding a SERVICE or PROBE directive | crash evidence; 3 such deaths → LATCHED; the record persists for the next registration under that name |
| Corrupt fault record | LATCHED (reason `record-corrupt`); the record is replaced with a valid LATCHED one |
| Fault record missing although the state index lists it, or the state index is corrupt or (strict mode) absent | LATCHED (reason `record-corrupt`); the doubt (`STATUS LOST`) is persisted until `irqf-svcd -I` (hardening pass, `GENERIC_DEPLOYMENT_GUIDE.md` §9.2) |
| A second `irqf-svcd` on the same name | refused at start (exit 1); the running instance is untouched |
| Directive queue overflow (driver not polling) | `dropped` counter; never blocks the service |
| Driver stops reporting within its heartbeat lease (API 2) | `HEARTBEAT_MISSED`, quarantine (reason `heartbeat`), one strike per episode |
| SERVICE directive outstanding beyond `svc_timeout_ns` (API 2) | `SVC_TIMEOUT`, quarantine (reason `svc-timeout`); a late report is counted, not punished |
| Driver cannot carry out MASK or SOURCE_OFF (API 2) | `DIRECTIVE_FAILED`, LATCHED (containment impossible) |
| Repeated reports without a directive (API 2) | 8 in a row: `CONTRACT`, quarantine |
| Service restarts (API 2) | new `instance`; old handles stale; drivers reconnect and re-register; fault records restore LATCHED |
| Registration of a dead name by another user (API 2) | `IRQF_E_PERM` (same euid or root only) |

Every one of these is recorded in the registration's fault history (`irqf_client_history`, `irqf-svcctl history`), with crash, disconnect, service timeout, missed heartbeat, driver-reported storm and device fault kept apart (`docs/DRIVER_API_REFERENCE.md` §7).
