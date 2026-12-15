# Real driver integration

This document describes how a separate QNX driver process integrates with IRQ-Fence through the public API only, the example driver that does it, the ownership and safety review, the liveness (health) features, and what was validated where.

Labels used for every result:
- **[SYNTHETIC]** — a software event source; no hardware interrupt exists.
- **[RHI]** — a real hardware interrupt on the Raspberry Pi 4 (PL011 UART2, vector 153, internal loopback).
- **[SFI]** — synthetic fault injection on a real line (a transmit cause that is enabled and never cleared).
- **[API] / [PROCESS]** — protocol behaviour / process lifecycle.

## 1. The sample driver (`examples/qnx/irqf_sample_driver/`)

A complete, independent QNX driver. It is **not** part of IRQ-Fence: it includes only `include/irqf/*.h` and links only `libirqf_client`. The `Makefile` beside it builds it from an installed package.

| Part | File |
|---|---|
| Driver: resource manager, event thread, integration | `irqf_sample_driver.c` |
| Backend interface (the device) | `sample_backend.h` |
| SYNTHETIC backend (default build) | `sample_backend_synth.c` |
| HARDWARE backend (optional Pi 4 adapter) | `adapters/rpi4_pl011/sample_backend_pl011.c` |

What the driver does:
1. **Resource manager** at `/dev/irqf-sample/NAME` (mode 0644): `cat` prints its status (driver counters, the service's view, the backend's registers/counters); writing a command (root only) drives it.
2. **Owns its interrupt.** The hardware backend attaches its vector with `InterruptAttachEvent(_NTO_INTR_FLAGS_EXCLUSIVE | TRK_MSK | NO_UNMASK)` — EBUSY if any other driver has it, and then the driver does not start. The synthetic backend raises the same pulse from a generator thread and models a level-triggered line (held masked until unmasked).
3. **Registers** with `irqf-svcd` in DRIVER_MANAGED mode (`MASK_LINE | SOURCE_CTL | PROBE | SVC_REPORT | ADMISSION | NOTIFY`, plus `HEARTBEAT` with `-H`), with the line masked and the device causes off. It negotiates: if the service refuses NOTIFY (`irqf-svcd -N`) it registers again without it and **polls** every 10 ms, widening its hold window so that k_defer holds still fit (L-51).
4. **Reports** every interrupt (`irqf_client_event`) and executes the decision through its **own** operations with `irqf_client_execute()`: mask/unmask (`InterruptMask/Unmask` with its own flag, because those calls nest), source off/on (device interrupt enable), probe (re-initialise + self-test), service (one bounded pass, duration measured and reported).
5. **Heartbeat** from the event thread itself (the thread that services the device), so a hang of that thread is visible.
6. **Reports failures** of its operations (`irqf_client_directive_failed`).
7. **Service loss**: on `IRQF_E_UNAVAIL` it masks its line and switches its source off (its own fail-safe choice), then reconnects every 200 ms; it re-registers, and the fault record makes a LATCHED registration stay LATCHED. Even an idle driver checks the service every 200 ms, so a restart is noticed without traffic.
8. **Clean exit** on SIGTERM/SIGINT: mask, source off, unregister, detach. A fatal signal runs the backend's async-signal-safe `quiesce` (device interrupt enable = 0) and re-raises.

Fault-injection commands (root only, for the tests): `report-storm`, `device-fault`, `device-timeout`, `health ok|degraded`, `self-recover`, `bogus-report N`, `hang`/`resume`, `crash-in-service`, `fail-mask|fail-unmask|fail-source-off|fail-probe-run N`, `slow-service MS`, `heartbeat on|off`, `drain`, `exit`; backend: `storm on|off`, `rate HZ`, `burst N`, `probe-fail on|off` (synthetic), `tx N`, `storm on|off` (PL011 test build, loopback only).

> The synthetic build is a **resource-manager sample with a documented software event source**. It is not presented as a hardware interrupt driver. The hardware evidence comes only from the PL011 build (section 4).

## 2. Integration API completeness (Phase 1 audit)

| # | Requirement | Where |
|---|---|---|
| 1 | registration | `irqf_client_register`; name rules; adoption of a DEAD registration |
| 2 | capability negotiation | dcaps/want_scaps rules, degrade flag, NOTSUP fallback (`docs/DRIVER_API_REFERENCE.md` §3) |
| 3 | identity and ownership | owner = the registering connection; pid/euid from `ConnectClientInfo()`; adoption only by the same uid or root; operator actions root only |
| 4 | activity reporting | `event`, `service_done`, `probe_done`, `heartbeat` |
| 5 | event accounting | `events`, `passes`, `holds`, `unadmitted`, `proto_violations` |
| 6 | service duration | `service_done(dur_ns)` → `svc_ns_total/max`, `over_cost` vs `cost_ns` |
| 7 | budget | token bucket per registration; optional per-CPU ledger (`-C`) |
| 8 | quarantine/recovery directives | `MASK`, `SOURCE_OFF`, `PROBE`, `SERVICE`, `SOURCE_ON`, `UNMASK`; `irqf_client_execute` |
| 9 | disconnect/crash | `_PULSE_CODE_DISCONNECT` → `DRIVER_CRASH` (SERVICE/PROBE outstanding) or `DISCONNECT` |
| 10 | concurrent registrations | 32 per instance; threads may share a connection; the registry serialises |
| 11 | reconnection / service restart | `irqf_client_reconnect`, service `instance`, stale handles, fault records |
| 12 | error handling | `IRQF_E_*` contract; `directive_failed`; contract-violation quarantine |

API version 2 adds the heartbeat lease, the service timeout, the directive-failure report, the fault history, the process identity and the service instance. A version-1 client is refused with `IRQF_E_VERSION` (the message layout changed).

## 3. Ownership and safety review (Phase 3)

| Question | Answer and mechanism |
|---|---|
| Who touches the interrupt? | Only the driver process. `irqf-svcd` attaches no interrupt and maps no device memory (checked on hardware: H1c). The driver's attach is exclusive (EBUSY both ways: H2a, and `host_pl011_hw.sh` G4). |
| Can a client act on another driver's registration? | No. Reports, poll, notify, unregister, heartbeat and directive_failed need the owning connection (`IRQF_E_PERM`). Quarantine/recover need the owner or euid 0. Telemetry is readable by all. Tested with three uids (T14). |
| Can a crashed driver's registration be taken over? | Only by the same uid or root (identity from the kernel, not from the message). |
| Stale handles after a service restart? | The handle includes a generation and a per-start seed, so an old handle is `IRQF_E_NOENT` (T12). |
| Two threads of one driver? | The sample driver gives all integration calls to one event thread; the resource manager thread posts commands through a mutex-protected mailbox and a pulse. The client library holds a read lock per call and a write lock for `reconnect`, so a reconnect never races a send. |
| Interrupt mask nesting | `InterruptMask/Unmask` nest in QNX. The driver keeps its own masked flag, so a duplicated MASK or UNMASK directive cannot unbalance the kernel count; the kernel masks on delivery (`TRK_MSK`), which the driver records. |
| Service crash or restart | The driver gets `IRQF_E_UNAVAIL`, masks and switches the source off, reconnects. LATCHED stays LATCHED (H4b–H4c, T12). |
| Driver crash | The kernel releases the vector (H5c); the service records `DRIVER_CRASH` and counts device evidence (H5b, T09). The device may still have causes enabled (IMSC 0x450 measured after SIGKILL) — **but the line is detached, so nothing is delivered**; the next driver re-initialises the device before enabling it. |
| Signals | Fatal signals: async-signal-safe quiesce, then default action. SIGKILL cannot be caught; see the previous row. |
| A report after a timeout | Accepted and counted as `late_reports`, never as a violation, so a slow but correct driver is not punished twice. |
| A driver that cannot mask | `directive_failed(MASK)` → LATCHED: if containment is impossible the registration stops granting service (T19). |
| Asynchronous notification | `MsgRegisterEvent()` (QNX 8 secure events): the service can only deliver the event the driver registered. |

Defects found and fixed during this work:
- An idle driver that used notification never noticed a service restart (a dead server sends nothing). Fix: check every 200 ms (T12).
- A polling driver could not be quarantined with the default hold window (L-51). Fix in the sample: hold window = 2 × k_defer × poll period when it falls back to polling (T15).
- The hardware validation script ran `svc` (a shell function) inside `sh -c`, so two checks passed or failed for the wrong reason. Fixed and re-run.

## 4. Liveness, timeouts and fault classification (Phase 4)

| Failure | How it is detected | Result |
|---|---|---|
| Driver process crash (with SERVICE/PROBE outstanding) | connection loss pulse | `DRIVER_CRASH`, `crashes++`, latch after 3 |
| Driver exit without unregistering (idle) | connection loss pulse | `DISCONNECT` (not evidence) |
| Service routine too slow | SERVICE outstanding > `svc_timeout_ns` | `SVC_TIMEOUT`, quarantine reason `svc-timeout` |
| Driver event thread hung | no report within `heartbeat_ns` | `HEARTBEAT_MISSED`, quarantine reason `heartbeat` (one strike per episode); `HEARTBEAT_RESUMED` when it comes back |
| Storm detected by the bucket | k_defer holds within the hold window | quarantine reason `defer-limit` |
| Storm detected by the driver | `irqf_client_fault(STORM)` | `DRIVER_STORM`, reason `driver-storm` |
| Device hardware fault | `irqf_client_fault(HAL/TIMEOUT)`, health FAILED, service result HAL_ERROR | `DEVICE_FAULT`, reason `hal-error` / `device-timeout` |
| Driver cannot carry out a directive | `irqf_client_directive_failed` | `DIRECTIVE_FAILED`; MASK/SOURCE_OFF → LATCHED |
| Contract violation | 8 consecutive reports without a directive | `CONTRACT`, quarantine reason `contract` |

**Limits.** The service sees only messages and connection loss. It does **not** detect arbitrary kernel or driver hangs: a hung driver is detected only if it registered a heartbeat lease and the heartbeat comes from the thread that does the work. A driver that sends heartbeats from a separate thread while its interrupt thread is stuck is not detected. Quarantine on a missed heartbeat makes the service stop granting service; containment still depends on the driver's own line being masked (it is, while an event is held, and the driver masks on service loss). The service cannot mask a line it does not own.

## 5. Validation

| Suite | Environment | Result |
|---|---|---|
| `irqf-test-fw` (portable registry/FSM incl. API 2) | Pi, QNX 8.0.0, clang 22.1.8, and `build_portable.sh` (`-std=c11 -pedantic-errors -Wshadow -Werror`, no QNX headers) | 534 passed, 0 failed |
| `irqf-test-qnx` (in-process service, mock drivers) | Pi, root | 95 passed, 0 failed |
| `irqf-test-rdi` — **this integration**: separate service + separate sample driver processes, T01–T20 | Pi, root, [SYNTHETIC][API][PROCESS] | 160 passed, 0 failed (3 consecutive runs) |
| `irqf-test-rdi` after the hardening pass, T01–T26 | Pi, root | **203 passed, 0 failed** (`evidence/hardening/`) |
| `sample_driver_pl011_hw.sh` — the same driver with the PL011 backend, H0–H5 | Pi 4, [RHI] and [SFI on RHI] | 29 passed, 0 failed |
| `package_install_test.sh` — package only, no source tree | Pi | 14 passed, 0 failed |
| leak check — 30 driver lifetimes (20 SIGTERM, 10 SIGKILL) against one service | Pi | descriptors 8 → 8, heap unchanged, no stale registration beyond the one DEAD entry kept for adoption |
| RC2 regression: `irqf-test-core` 395, `host_pl011_hw.sh` G0–G4, `rc2_hw_extended.sh` X1–X8 (branch binaries) | Pi 4 | unchanged behaviour |
| `run_framework_validation.sh`, `check_platform_independence.sh` | Pi | pass; PLATFORM_INDEPENDENT |

`irqf-test-rdi` groups (each check printed with its label): T01 registration · T02 capability negotiation · T03 event reporting · T04 service-time accounting · T05 token-budget exhaustion · T06 quarantine directive delivery · T07 driver execution of quarantine · T08 recovery and re-registration · T09 crash and disconnect · T10 multiple independent drivers · T11 concurrent registrations · T12 service restart · T13 invalid requests (incl. malformed messages) · T14 unauthorized control (three uids) · T15 unsupported capability (NOTIFY refused → polling) · T16 clean shutdown · T17 heartbeat lease / hang · T18 service timeout · T19 directive failure → latch · T20 driver storm vs device fault vs bucket storm.

Hardening pass:
- **T21** OBSERVED: advice only, with no enforcement.
- **T22** crash inside PROBE: counted as device evidence.
- **T23** a second `irqf-svcd` on the same name: refused.
- **T24** `irqf-svcd` SIGKILLed while a driver holds SERVICE: the driver stays safe, reconnects, and its record survives.
- **T25** fail policies: `ungoverned` starts without the service, keeps to its budget under a storm and hands over when the service appears; `safe` refuses to start without the service (exit 3).
- **T26** a 33rd registration: `IRQF_E_NOSPC`.

Persistence (`tests/qnx/test_persistence.sh`, P01–P13, 52/52) and lifecycle (`tests/qnx/test_lifecycle.sh`, L0–L10, 32/32) are separate scripts.

Hardware run (`sample_driver_pl011_hw.sh`): H0 refusals (no base, UART0, storm in a release build); H1 the driver owns vector 153, real RX interrupts reported 1:1 (driver events = service events), service owns no interrupt; H2 the generic IRQ-Fence host is refused EBUSY while the driver owns the line; H3 a stuck TX cause is quarantined by the driver's own mask and IMSC, no events reach the service while quarantined, recovery through the real PL011 probe and loopback self-test, RX served again; H4 LATCHED survives a service restart, operator recover through the driver's probe; H5 a driver crash in SERVICE is `DRIVER_CRASH`, the kernel releases the line, a new driver adopts the registration.

Evidence: `evidence/driver_integration/`.

## 6. What this is not

- Not a native io-char driver integration; no third-party production driver was integrated (the example is ours).
- No physical (external) storm; the hardware storm is a stuck cause injected on the real line.
- No device-assertion → kernel-entry latency measurement (kernel delivery → driver → done *was* measured from the kernel trace, `PERFORMANCE_METHODOLOGY.md`); no HAM integration (absent from the image).
- Validated only on QNX 8.0.0 on one Raspberry Pi 4B; not on QNX 8.0.5, 7.x or x86_64; the SDP cross-compile route was not available and is not verified.
