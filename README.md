# IRQ FENCE: interrupt governance and fault containment for QNX

IRQ-Fence is a **QNX-native, hardware-independent framework** that bounds, contains and remembers interrupt storms. It provides:
- a **token bucket** that limits how often a device may be serviced;
- a six-state **governor** that quarantines a misbehaving device, probes it with exponential back-off and latches it after repeated failure;
- a CRC-protected **fault record**, so a restarted driver does not walk back into the same fault;
- a **guard and supervisor** that turn crashes and hangs during device service into evidence;
- a per-CPU **admission ledger**.

The governance core is portable ISO C11. The QNX layer uses only documented QNX Neutrino interfaces. Device drivers integrate through a small API or a device module, and no hardware is built into the framework.

> **Who owns the hardware.** Interrupt routing, the vector of a device, its registers, how its causes are cleared, its reset and its service routine stay with the **QNX driver and the BSP**. IRQ-Fence decides *when* to mask, disable causes, probe, recover or latch. It either performs that through a device module on a line it owns exclusively, or it tells the owning driver what to do. It never attaches to an interrupt another driver owns, and it never assumes QNX can observe another driver's interrupts: no such universal interface exists.

**Status.**
- **Branch `feature/qnx-native-independent`:** the framework described here. Verified on **QNX 8.0.0** (Raspberry Pi 4B as the test machine), with **simulated** interrupts for the generic parts and with the PL011 reference adapter for real hardware interrupts.
- **Driver integration API version 2** on this branch: heartbeat lease, service timeout, directive-failure reports, fault history, kernel-checked identity; an **independent sample driver** (`examples/qnx/irqf_sample_driver/`) that owns its interrupt and integrates through the public API only, and a **deployment package** (`build/make_package.sh`, `deploy/generic/`). See [`docs/REAL_DRIVER_INTEGRATION.md`](docs/REAL_DRIVER_INTEGRATION.md) and [`docs/PRODUCTION_READINESS.md`](docs/PRODUCTION_READINESS.md).
- **Release RC2 (build 29)**, the Pi-specific driver, is preserved unchanged on `main` and as the reference adapter here.

See [What is and is not claimed](#what-is-and-is-not-claimed).

---

## Architecture

| Layer | Directory | Content |
|---|---|---|
| A. Portable governance core (ISO C11, no OS calls) | `core/`, `telemetry/irqf_record.c`, `telemetry/irqf_tele.c`, `ledger/irqf_ledger*.c`, `include/irqf/irqf_api.h` | token bucket, FSM, **owned-line executor** `irqf_gov`, **integration registry** `irqf_registry`, configuration, fault record, telemetry, ledger |
| B. QNX OS integration | `fw/qnx/irqf_qnx_compat.c`, `irqf_qnx_line.c`, `telemetry/irqf_mirror.c` | compile-time feature detection, run-time capability checks, exclusive interrupt attach, synthetic line, persistence |
| C. QNX service integration | `fw/qnx/irqf_host.c`, `fw/qnx/irqf_svc_server.c`, `fw/client/` | generic **OWNED host** (one line, one device module); **`irqf-svcd`** integration service for drivers that keep their interrupts; client library |
| D. Device / driver interfaces | `include/irqf/irqf_client.h`, `irqf_dev_ops_t` in `core/irqf_gov.h`, `adapters/` | `adapters/mock` (software device, generic); `adapters/rpi4_pl011` (optional Raspberry Pi 4 reference) |

Three integration modes, chosen by who owns the interrupt:

| Mode | Interrupt owner | IRQ-Fence role |
|---|---|---|
| **OWNED** | IRQ-Fence (`InterruptAttachEvent`, exclusive: refused with `EBUSY` if taken) | governs directly through a device module |
| **DRIVER_MANAGED** | the existing driver | decides; the driver carries out directives (mask, source off, probe, service, source on, unmask) |
| **OBSERVED** | the existing driver | accounting and storm detection; advisory only |

Documentation:
- [`docs/QNX_NATIVE_ARCHITECTURE.md`](docs/QNX_NATIVE_ARCHITECTURE.md): layers, QNX APIs used, threads, failure behaviour.
- [`docs/QNX_DRIVER_INTEGRATION.md`](docs/QNX_DRIVER_INTEGRATION.md): client API, capability negotiation, ownership/concurrency/lifecycle/error contracts, writing a device module.
- [`docs/DRIVER_API_REFERENCE.md`](docs/DRIVER_API_REFERENCE.md): every call, field, directive, history kind and error of API version 2.
- [`docs/REAL_DRIVER_INTEGRATION.md`](docs/REAL_DRIVER_INTEGRATION.md): the independent sample driver, the ownership and safety review, liveness and fault classification, validation.
- [`docs/PRODUCTION_READINESS.md`](docs/PRODUCTION_READINESS.md): what is ready, the validation boundary, what a product still needs.
- [`deploy/generic/INSTALL.md`](deploy/generic/INSTALL.md): installing the generic package.
- [`docs/QNX_API_COMPATIBILITY.md`](docs/QNX_API_COMPATIBILITY.md): version check, feature detection, run-time capabilities, safe failure.
- [`docs/SUPPORTED_QNX_VERSIONS.md`](docs/SUPPORTED_QNX_VERSIONS.md): QNX 8.0.0 only, and why.
- [`docs/GENERIC_DEPLOYMENT_GUIDE.md`](docs/GENERIC_DEPLOYMENT_GUIDE.md): package, configuration, operation.
- [`docs/PLATFORM_INDEPENDENCE_AUDIT.md`](docs/PLATFORM_INDEPENDENCE_AUDIT.md): what was hardware-specific and where it went (including the RC2 → branch path map).
- [`docs/VALIDATION_MATRIX.md`](docs/VALIDATION_MATRIX.md): every test, its class (simulated / hardware) and its result.

## Build and test without hardware

On a QNX 8.0.0 target with its native compiler, from the source root:

```sh
sh build/build_portable.sh                 # portable core: -std=c11 -pedantic-errors, no QNX headers; 534 tests
sh build/build_framework.sh                # generic framework -> out/fw (fails if a PL011 symbol appears)
sudo out/fw/irqf-test-qnx                  # QNX integration suite: 95 checks, simulated interrupts
sudo out/fw/irqf-test-rdi -b out/fw        # real-driver integration: service + independent driver processes, 203 checks
sh build/make_package.sh && sh tests/qnx/package_install_test.sh   # deployment package, installed and tested
sh tests/qnx/run_framework_validation.sh   # everything above + host and service scenarios
sh tests/check_platform_independence.sh
sh tests/run_all_validation.sh             # ALL of it in one run: PASS/FAIL/BLOCKED/NOT_TESTED report (report.tsv, report.json)
```

Further suites of the hardening pass (all in `tests/run_all_validation.sh`):
- `tests/qnx/test_persistence.sh`: restart, missing or corrupt records, state index, strict mode.
- `tests/qnx/test_lifecycle.sh`: install, boot entry point, upgrade, rollback, stop.
- `tests/qnx/bench_run.sh` and `tests/qnx/soak.sh`: load, latency percentiles, endurance.
- `tests/check_cross_compile.sh`: x86_64 compile-only and ABI layout.
- `tools/security_scan.sh`: secrets and private data. It runs on the host and needs git.

Integration service and drivers:

```sh
sudo out/fw/irqf-svcd -s /tmp/irqf_state &
out/fw/irqf-mockdrv -N disk0 -d 2500 -r 100 -x 100   # a mock driver with a synthetic storm
sudo out/fw/irqf-sample-driver -n demo0 -H 100 &     # independent sample driver (synthetic source), heartbeat lease
echo 'storm on' | sudo tee /dev/irqf-sample/demo0    # -> QUARANTINED through the driver's own mask
out/fw/irqf-svcctl list; out/fw/irqf-svcctl history demo0
```

## Optional reference adapter: Raspberry Pi 4 / PL011

`adapters/rpi4_pl011/` contains all hardware-specific code:
- the RC2 driver `devc-irqf` (unchanged logic), its demo and its hardware regression;
- `irqf-host-pl011`, which is the generic host plus a PL011 device module.

See `adapters/rpi4_pl011/README.md`.

| Measured on the branch (Pi 4B, QNX 8.0.0, internal loopback) | Result |
|---|---|
| RC2 unit tests, branch build | **395 passed, 0 failed** |
| RC2 hardware regression with the branch binaries | all groups reproduce RC2; containment 6.3 ms; deployed build 29 untouched |
| Generic host on the PL011, synthetic stuck source, 3 trials | 5 strikes → **LATCHED** each time; containment 6.28–6.93 ms after the first refused interrupt (2 runs) |
| Ownership | generic host refused (`EBUSY`) while `devc-irqf` owns vector 153, and vice versa |
| Independent sample driver owning vector 153 (`sample_driver_pl011_hw.sh`) | real RX interrupts reported 1:1; stuck cause quarantined by the driver's own mask and recovered through the real probe; LATCHED across a service restart; crash → `DRIVER_CRASH`; EBUSY both directions with the generic host |

### RC2 release (build 29), unchanged on `main`
- Verified results: 395 unit tests; a hardware regression with 9/9 automatic checks; synthetic storm contained and latched in 3/3 trials (6.32–7.27 ms); latch survives restart; guard crash/hang evidence; corrupt-record fail-safe; ledger as uid 1000; 2930-byte UART round trip.
- Evidence: `evidence/demo/final/`, `docs/FINAL_SUBMISSION_REPORT.md`.
- Byte-identical reproduction of build 29 (`docs/BINARY_HASHES.md`) works from the `main` tree only. The paths moved on this branch, and debug information embeds them.
- The RC2 documents keep their RC2 paths (see the map in the audit).

**About "storms":** every storm in this repository is **controlled fault injection**: a software mock device, or the PL011 test build that enables TX interrupts and never clears them. None is a physical or electrical fault.

## What is and is not claimed

| Area | Status |
|---|---|
| QNX version | **QNX 8.0.0 on AArch64 only.** Other releases are refused at compile time unless explicitly overridden. QNX 8.0.5, 7.x are **not** claimed. x86_64 **compiles** with the same ABI layout (compile-only check) but was never linked or run, so it is not claimed either (`docs/SUPPORTED_QNX_VERSIONS.md`, compatibility matrix). |
| Hardware independence | The generic framework contains no hardware code (checked mechanically). Real hardware was validated **only** with the Pi 4 PL011 in internal loopback. No other device or board was tested. |
| Driver integration | The client API was exercised by the mock driver and by the independent sample driver (synthetic source everywhere; the real PL011 line on the Pi). **No third-party or production QNX driver was integrated (PENDING: none was available).** |
| Hang detection | Only through a heartbeat lease a driver asks for (sent from its servicing thread) and a service timeout. **Arbitrary kernel or driver hangs are not detected.** |
| Interrupt observation | IRQ-Fence does **not** observe interrupts of lines it does not own; drivers report them. |
| Faults | Storms, crashes and hangs are **synthetic fault injection**. |
| io-char | **Not a native io-char driver** (no io-char SDK on the image). `/dev/ser9` in the RC2 adapter is a raw resource manager plus a PTY bridge. |
| HAM | **Not integrated**: HAM is absent from the image (checked) and was not emulated. The guard, the supervisor and service-restart survival are the substitute. |
| Latency | Kernel interrupt **delivery** → driver → service → done was measured from the kernel trace on the real PL011 line (p50 66 µs, p99 107 µs, n = 300). **Device assertion → kernel entry was not measured.** (`docs/PERFORMANCE_METHODOLOGY.md`) |
| Reboot persistence | Records survive process restarts and shm loss. Missing or corrupt records and a lost state index are detected and latch (state index). **No controlled reboot or power-loss test.** |
| Boot start | `irqf-boot.sh` and install/upgrade/rollback were tested by hand (`test_lifecycle.sh`). **Not run at a real boot.** |
| Production readiness | **Not production-ready** (`docs/PRODUCTION_READINESS.md`): no real driver integrated, one board, no real boot. |

## Known limitations
See `docs/KNOWN_LIMITATIONS.md` (L-01 … L-72) and the task mapping in `docs/HARDENING_CHECKLIST.md`. Framework-specific items:
- **L-51:** polling drivers need `hold_window ≥ k_defer × poll period`.
- **L-52:** the service has a single receive thread and 32 registrations.
- **L-53:** OBSERVED mode is advisory only.
- **L-54:** a death outside SERVICE/PROBE is not evidence.
- **L-55:** RC2 hashes are reproducible only on `main`.
- **L-56 (updated):** only drivers written in this project (mock, sample) have used the client API.
- **L-67 … L-72 (hardening pass):** a wiped empty state directory without strict mode; record fsync stalls the single receive loop (up to 231 ms on SD); the ungoverned fail policy has no quarantine; no real boot; x86_64 compile-only; private hotspot addresses remain in git history.
- **L-57 … L-66:** API 2 limits: hang detection is a message lease, a crash leaves the device's own interrupt enable as it was (the line is released), no boot-time start tested, no SDP route, see the file.

The RC2 limitation **L-50** (lost RESET under an ignored SIGHUP) is fixed in the generic host; the RC2 driver keeps it.

## Repository structure
```
include/irqf/   public API: irqf_api.h (portable types), irqf_client.h (QNX driver API), irqf_names.h (names for logs)
examples/qnx/irqf_sample_driver/   independent sample driver (public API only; synthetic backend; Makefile for an installed package)
deploy/generic/ package files: INSTALL.md, irqf-svcd.conf.example, irqf-start.sh, irqf-stop.sh
core/           portable core: bucket, FSM, gov (owned-line executor), registry, config, ring, stats
telemetry/      fault record, seqlock telemetry, disk mirror
ledger/         admission ledger core, protocol, store
fw/qnx/         QNX layer: compat, line, generic host, integration service, protocol, mock host/driver
fw/client/      driver-side client library
fw/tools/       irqf-svcd, irqf-svcctl, irqf-mockdrv, irqf-caps
guard/, supervisor/   crash/hang guard and its supervisor
qnx/            irqf-ledgerd (/dev/irqf/ledger resource manager)
tools/          telemetry viewer, signal launcher, timer characterisation
adapters/mock/          software device (generic)
adapters/rpi4_pl011/    OPTIONAL Raspberry Pi 4 reference: PL011 HAL, generic-host adapter, RC2 driver, demo, hardware tests, Pi build/deploy
tests/          test_core.c (RC2, 395), test_framework.c (portable), qnx/ (integration suite, real-driver suite, package test, validation script), check_platform_independence.sh
build/          build_portable.sh, build_framework.sh, make_package.sh, Makefile.host
docs/           architecture, integration, compatibility, deployment, audit, validation; RC2 documents
evidence/       raw output: driver_integration/ and framework/ (this branch), demo/, rc2/, rc1/, hw/ (RC2)
```

## Licence
No licence has been granted yet. All rights are reserved by the author until a licence file is added.

Project history: `docs/PROJECT_HISTORY.md`.
