# IRQ FENCE: interrupt-storm containment for QNX OS 8.0

IRQ-Fence is a QNX user-space driver framework that **bounds, contains and remembers interrupt storms**.
- A token bucket limits how often the interrupt handler may run.
- A governor state machine quarantines a misbehaving device and probes it with exponential back-off.
- A CRC-protected fault record latches the line so that a restarted driver does not walk back into the same fault.
- A guard and a supervisor turn process crashes and hangs into evidence.

**Status:** release RC2 (build 29) plus a terminal-demo addendum. Verified on a **Raspberry Pi 4B running QNX 8.0.0**, on the PL011 UART2 in **internal loopback**, with **synthetic (software-injected) faults**. See [What is and is not claimed](#what-is-and-is-not-claimed).

---

## Problem
A faulty or misconfigured device can raise interrupts faster than its driver can service them.
- On a real-time OS this *interrupt storm* steals CPU time from all lower-priority work, so deadlines are missed.
- Restarting the driver does not help: it re-attaches to the same faulty line.
- Usually nothing records why the device was shut off.

## How IRQ-Fence works

![Architecture](docs/ARCHITECTURE_DIAGRAM.svg)

| Component | Source | Responsibility |
|---|---|---|
| Token bucket | `core/irqf_bucket.c` | Every service pass needs a token (refill τ = 250 µs, burst B = 4). Without a token the interrupt stays masked and is *held* (state DEFERRED). |
| Governor FSM | `core/irqf_fsm.c` | Pure C11 policy with no side effects; it returns action flags. Too many holds, a stuck source, a HAL error or a failed probe is a **strike**: the line is masked, the device's sources are switched off (QUARANTINED), and after a 100 ms · 2^(s−1) back-off the device is **probed**. Strike 5 → **LATCHED**. |
| Fault record | `telemetry/irqf_record.c`, `telemetry/irqf_mirror.c` | 32-byte record, CRC-16, two copies in shared memory plus a disk mirror (tmp + fsync + rename). A valid LATCHED record makes a restarted driver start LATCHED; a corrupt record also yields LATCHED (fail-safe). Only an operator RESET (SIGHUP) with a clean probe re-arms the line. |
| Telemetry | `telemetry/irqf_tele.c` | 104-byte seqlock block in shared memory: state, strikes, reason, irqs, passes, holds, quarantines, probes, invariant counters. |
| QNX driver | `qnx/irqf_drv.c`, `qnx/irqf_dev.c`, `qnx/irqf_pty.c` | One handler thread (SCHED_FIFO 20) owns the UART registers. `InterruptAttachEvent` EXCLUSIVE; pulses for IRQ, token timer, 50 ms sentinel, STOP and RESET. Actions run in a fixed order: mask → source off → probe → service → source on → unmask → timers → save. |
| PL011 HAL | `uart/pl011.c`, `uart/irqf_ring.c` | Bounded service passes, quiesce, loopback self-test, SPSC rings. |
| Guard | `guard/irqf_guard.c` | Spawns the driver and reads a phase byte. A crash or hang while servicing the device is *device evidence*; 3 of them latch the line. |
| Supervisor | `supervisor/` | Restarts a dead or hung guard with back-off, after stopping the guard's orphaned driver. |
| Admission ledger | `ledger/`, `qnx/irqf_ledgerd.c` | `/dev/irqf/ledger` resource manager for per-CPU interrupt-budget admission. Runs as uid 1000 after setup. |
| Tools | `tools/` | `irqf-demo.sh` (terminal demo), `irqf_tele_dump.c` (`irqf-tele` read-only viewer), `irqf_sigdfl.c` (`irqf-sigdfl` launcher), `pl011_peek.c`, `irqf_timing.c`. |

Design notes: `docs/ARCHITECTURE_OVERVIEW.md`, `docs/ARCHITECTURE.md`, `docs/SUPERVISOR_DESIGN.md`, `docs/LEDGER_PERSISTENCE.md`, `docs/IOCHAR_INTEGRATION.md`, `docs/DESIGN_DECISIONS.md`.

## Target and hardware

| Item | Value |
|---|---|
| Board | Raspberry Pi 4B (BCM2711, 4 × Cortex-A72, AArch64) |
| OS | **QNX 8.0.0** (`uname`: `QNX qnxpi 8.0.0 2026/06/05-16:21:14EDT RaspberryPi4B aarch64le`) |
| Toolchain | QNX clang 22.1.8, native on the target; `-std=c11 -D_QNX_SOURCE -O2 -g -Wall -Wextra -Werror` |
| Interrupt line | PL011 UART2 at `0xfe201400`, vector 153 (0x99), otherwise unused |
| UART mode | **Internal loopback** (`UARTCR.LBE`); no pins are driven |
| Untouched | Console UART (vector 0x7d), boot configuration, pin mux, clocks, interrupt routing, system services |

## Build and deploy (on the target)
No QNX SDP is needed: the image's own compiler builds everything. Copy the source tree to `~/irqf` on the Pi, then:
```sh
cd ~/irqf
sh build/build_native.sh            # release build into out/native (test variant: sh build/build_native.sh test)
sh build/rebuild_deploy_native.sh   # both variants + unit tests, then deploy to /data/IRQ-Fence/bin (keeps the old binaries in bin_prev/)
sh tools/build_demo_tools.sh        # demo helpers into /data/IRQ-Fence/demo/bin only
```
Set your target's address in `build/pi_target.conf` (`IRQF_PI_HOST=<PI_ADDRESS>`). Details: `docs/BUILD_GUIDE.md` and `docs/DEPLOYMENT_GUIDE.md`.

This repository is **source-only**. The expected SHA-256 of every binary is in `docs/BINARY_HASHES.md`, and a rebuild reproduces them byte-for-byte.

## Run the demo
```sh
cd ~/irqf && sh tools/irqf-demo.sh        # interactive menu; or: sh tools/irqf-demo.sh <0-9>
```
| Option | Action |
|---|---|
| 1 | Start the service: supervisor → guard → driver |
| 2 | Loopback traffic |
| 3 | Synthetic storm |
| 4 | Live telemetry and token bucket |
| 5 | Quarantine status |
| 6 | Recovery and latching |
| 7 | Fault records |
| 8 | Everything |
| 9 | Regression suite |
| 0 | Exit and clean up |

Every option runs the real binaries and prints their complete output and exit codes. Guide: `docs/TERMINAL_DEMO_GUIDE.md`. Video plan: `docs/VIDEO_DEMONSTRATION_GUIDE.md`.

**About the "storm":** it is **controlled software fault injection**. The test build (`devc-irqf-test -x`) enables the UART TX interrupt and never clears the interrupt causes. The PL011 then really keeps asserting its interrupt and the kernel really delivers it, but the fault is injected; it is not a physical or electrical fault.

## Measured results (Pi 4B, QNX 8.0.0, build 29)
Latest run: `evidence/demo/final/R03_latest_pi_regression_2026-12-15.txt`. All figures are user-space measurements.

| Test | Result |
|---|---|
| Unit tests on the target (`irqf-test-core`) | **395 passed, 0 failed** |
| Hardware regression (demo option 9) | **PASS**, exit 0; 9/9 automatic checks |
| Synthetic storm, 3 trials | Contained and **LATCHED** every time; containment 6.32–6.33 ms after the first interrupt *pulse received by the driver* (R03; 6.32–7.27 ms across all final runs) |
| Token bucket during the storm | 29 service passes per 200 ms against a bound of 804; 40 holds per episode (`D06`) |
| Latch survives a driver restart; RESET re-arms | PASS (`D08`, `R02`, R03 S2) |
| Guard: 3 crashes in SERVICE → LATCHED; hang detection; false-latch prevention | PASS (R03 S3, H1, H2) |
| Corrupt fault record → LATCHED (fail-safe) | PASS (R03 S4) |
| Admission ledger as uid 1000; second driver refused | PASS (R03 I2) |
| UART data path | 2930 bytes identical (R03 C1); 4096 bytes identical through the PTY (`D04`) |
| Timer characterization | Lateness mean ≈ 0.69 ms, max < 1 ms (1 ms system tick) |
| Cleanup | Vector 0x99: 0 owners; console 0x7d untouched; 0 stray processes |
| Reproducibility | 9/9 build-29 binaries rebuilt byte-identical from this source (`F02`, `R01`) |
| Launcher validation | 26/26, including error paths (`F04`) |

The acceptance table is in `docs/FINAL_SUBMISSION_REPORT.md`. The evidence index is in `evidence/demo/final/README.md`.

## What is and is not claimed
| Area | Status |
|---|---|
| QNX version | **Measured on QNX 8.0.0 only.** QNX 8.0.5 compatibility is not claimed. |
| UART | **Internal loopback only.** No external UART or physical interrupt-storm testing. |
| Faults | Storms, crashes and hangs are **synthetic fault injection**. |
| Client data path | `/dev/ser9` is a **raw resource manager**, plus a **PTY bridge** (`-P`) through `devc-pty`. It is **not a native QNX io-char driver**: no io-char library or headers are on the image. |
| HAM | **Not integrated**: HAM is not on the image. The guard and supervisor are the substitute. |
| Latency | **No kernel interrupt-entry latency** was measured (no trace decoder on the image). |
| Reboot persistence | The latch survives driver restarts and loss of shared memory. **No controlled reboot-persistence test was run.** The Pi restarted on its own several times; those restarts are not used as evidence. |

## Known limitations and future work
All limitations are listed in `docs/KNOWN_LIMITATIONS.md` (L-01 … L-50). The most important:
- **L-50:** the build-29 driver loses an operator RESET if it was started with SIGHUP ignored (for example under `nohup`). The demo works around this with `irqf-sigdfl`.
- **L-41:** the supervisor itself is not supervised.
- **L-40:** the PTY bridge polls termios changes.
- **L-45:** there is no kernel-latency trace decoder.
- **L-47:** the SDP cross-build makefiles were never run.

Future work:
- native io-char integration once its SDK is available;
- HAM integration;
- external UART wiring and physical fault tests;
- a controlled reboot / power-cut persistence test;
- kernel latency from a `tracelogger` capture;
- the L-50 driver fix (`SIG_DFL` before blocking SIGHUP).

## Evidence
| Folder | Content |
|---|---|
| `evidence/demo/final/` | Final verification: integrity (F01–F04), demo run (D01–D11), re-checks (R01–R03). Index in its README. |
| `evidence/demo/` | Terminal-demo development, **including failed initial runs (T05, V1, V2), kept on purpose** |
| `evidence/rc2/`, `evidence/rc1/`, `evidence/hw/` | Earlier release-candidate and hardware runs |
| `evidence/pi/`, `evidence/env/`, `evidence/recovery*/` | Target inspection and recovery records |

## Repository structure
```
core/         portable policy: token bucket, governor FSM, statistics
telemetry/    fault record, disk mirror, seqlock telemetry
uart/         PL011 HAL, SPSC rings
qnx/          QNX driver (devc-irqf), /dev/ser9 resource manager, PTY bridge, ledger daemon
guard/        crash/hang guard
supervisor/   guard supervisor
ledger/       admission ledger core and store
tools/        terminal demo, telemetry viewer, signal launcher, register peek, timing
tests/        unit tests (test_core.c), policy model, hardware scripts (tests/hw/)
build/        native build/deploy scripts, cross-build files (unverified), target config
docs/         architecture, guides, reports, limitations, traceability
evidence/     raw test and demonstration output
```

## Licence
No licence has been granted yet. All rights are reserved by the author until a licence file is added.

Project history: `docs/PROJECT_HISTORY.md`.
