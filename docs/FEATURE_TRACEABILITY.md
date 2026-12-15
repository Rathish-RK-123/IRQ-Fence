# IRQ-Fence — Feature Traceability

Status values: **Not started**, **Written**, **Compiled (Q1)**, **Host-tested** (C11 tests run), **Target-tested** (on the Pi, with evidence in `evidence/`).
> **Superseded:** current statuses are in `REQUIREMENTS_TRACEABILITY.md`. The sentence below describes the state before implementation.

As of the start of 2026-12-14 **nothing was implemented in this repository**. The proposal's `irqfence-final.zip` is not present, so its prior "host-tested" claims are not counted.

Layers: **[CORE]** portable C11 (`libirqf`), testable anywhere. **[QNX]** genuine QNX driver code. **[INJ]** synthetic fault injection (`IRQF_TEST` build only).

| # | Feature (proposal ref) | Layer | Source files (planned) | QNX APIs | HW resources | Status | Test procedure | Evidence required |
|---|---|---|---|---|---|---|---|---|
| F1 | Token bucket on passes + G2 guard (T1, M1) | CORE | `core/irqf.{h,c}` | — | — | Not started | Simulated storm; early timers ≤ 5 µs; 50 seeds; sliding 10 ms window | Test log: worst passes ≤ B+⌊Δ/τ⌋+2 at τ 0.5 and 0.25 ms |
| F2 | Six-state machine, strikes, backoff, trial, clean timer (§3, G11) | CORE | `core/irqf.c` | — | — | Not started | Stuck-source sim; state-table cell tests | Log: first quarantine time; LATCHED after 5 strikes |
| F3 | U1 mask/unmask pairing (N4) | CORE | `core/irqf.c` (action flags) | — | — | Not started | Counter check in every sim run | "0 violations" line |
| F4 | Reported-transition filter (G1) | CORE | `core/irqf.c` | — | — | Not started | 4 000 deferrals/s sim | Reported transitions = 1 |
| F5 | Latch record codec, 2× CRC, phase byte (I1) | CORE | `core/latch_codec.{h,c}` | — | — | Not started | Torn/corrupt write tests; newest-seq-wins; both corrupt → LATCHED | Test log |
| F6 | Evidence-gated start (I1, G5) | CORE | `core/irqf.c` `irqf_start()` | — | — | Not started | 5 IDLE deaths → ARMED; 3 SERVICE deaths → LATCHED | Test log |
| F7 | Seqlock telemetry | CORE | `core/seqlock.h` | (pthreads for test) | — | Not started | Concurrent writer/reader | "0 torn" |
| F8 | Ledger admission, lengthen C then B, never A (T3, M4, N5) | CORE | `ledger/ledger_core.{h,c}` | — | — | Not started | Over-cap scenario | C 500→750 µs; A untouched; ENOSPC case |
| F9 | Start-up check (M3) | CORE | `irqf_cfg_check()` | — | — | Not started | Edge values | 76 µs pass / 78 fail; 43 / 44 |
| F10 | PL011 HAL behind `apply_imsc()` gate (replaces 16550 HAL; I3) | QNX | `uart/hw_pl011.c` | `mmap_device_io` or `mmap_device_memory`, `in32`/`out32` | PL011 regs (UART0/2, to confirm), UART clock | Not started | Probe, loopback byte echo | Register dump + echo log on Pi |
| F11 | Interrupt attach, G4 start-up order | QNX | `qnx/main.c` | `ChannelCreate(_NTO_CHF_FIXED_PRIORITY\|_NTO_CHF_PRIVATE)`, `InterruptAttachEventPriority(..., EXCLUSIVE\|NO_UNMASK)`, `InterruptUnmask` | One GIC vector (to confirm unused) | Not started | `pidin irqs` before/after; line not unmasked before `irqf_start` | `pidin irqs` output, slog |
| F12 | Handler loop: pulses only, governed pass (§4 flow) | QNX | `qnx/main.c` | `MsgReceivePulse`, `SIGEV_PULSE_INIT` | — | Not started | Loopback flood | Telemetry: passes, deferrals |
| F13 | Token/phase/clean timers with tolerance, N1 deadline match | QNX | `qnx/main.c` | `timer_create`, `timer_settime`, timer tolerance, `PROCMGR_AID_HIGH_RESOLUTION_TIMER` | — | Not started | Storm; measure hold | E2 hold histogram |
| F14 | libio-char integration `/dev/serN` (E4) | QNX | `uart/devc_glue.c` (from BSP PL011 sample) | libio-char: `ttc()`, `tti()`, `tto()` | PL011 | Not started | 1 MB loopback both ways | `cmp` result, error counters |
| F15 | Control resmgr `/dev/irqf/ser9`: status, RESET | QNX | `qnx/control.c` | `resmgr_attach`, `iofunc_*`, `devctl` | — | Not started | `cat`/devctl status; RESET from LATCHED | Console capture |
| F16 | Runaway-source containment (T1, E2) | QNX | F11–F13 | — | PL011 loopback | Not started | Flood writer at full rate | Passes/10 ms ≤ bound; handler CPU% via `pidin`/`top`; RX overrun count |
| F17 | Stuck-source quarantine and latch (T2, E1) | QNX + INJ | `uart/hw_pl011.c` (`IRQF_TEST` skip-ICR fault) | — | PL011 | Not started | Inject the fault; observe state; time to QUARANTINED | Telemetry timestamps ≤ 10 ms; handler CPU → 0; LATCHED after 5 |
| F18 | Persistent latch + disk mirror (N6, E10) | QNX | `qnx/latch.c`, `qnx/report.c` | `shm_open`, `mmap`, `fsync`, `rename` | Writable fs | Not started | Latch → kill driver → restart → still LATCHED | Mirror file hexdump + state after restart (reboot part: not approved) |
| F19 | Reporter + slog/log of QUARANTINED/PROBING/LATCHED/STOPPING | QNX | `qnx/report.c` | `slog2f` or a file, doorbell pulse | — | Not started | Storm + quarantine | Log excerpt |
| F20 | Heartbeat / hang detection (T4, E7, I4) | QNX | `qnx/report.c`, `guard/irqf_guard.c` | HAM `ham_attach_self`, `ham_heartbeat`, `ham_condition` (if `ham` present); else shm heartbeat | — | Not started | Freeze the handler (INJ: `-H` hang) | Kill + respawn timestamps; detect ≈ 250 ms |
| F21 | Crash recovery, guard respawn, evidence latch (E6) | QNX + INJ | `guard/irqf_guard.c` | `posix_spawn`, `waitpid` | — | Not started | `kill -SEGV` during SERVICE (INJ) ×3; in IDLE ×5 | Respawn < 0.5 s; LATCHED after 3 SERVICE; ARMED after 5 IDLE |
| F22 | SCHED_SPORADIC 20/8, runmask CPU 1 (§4 matrix, E5) | QNX | `qnx/main.c` | `pthread_setschedparam(SCHED_SPORADIC)`, `ThreadCtl(_NTO_TCTL_RUNMASK)` | CPU 1 | Not started | `pidin` shows policy/prio; E5 critical task | `pidin` output; E5 deadline log (stretch) |
| F23 | Ledger resmgr process (E8) | QNX | `ledger/irqf_ledger.c`, `qnx/ledger_client.c` | resmgr, custom OCB, `ocb_free` | — | Not started | Two clients over cap | Notification log, ENOSPC |
| F24 | Least privilege (E11) | QNX | `qnx/main.c`, `qnx/opts.c` | `procmgr_ability`, `setuid` | `irqf` user on the Pi | Not started | Denied ability → EPERM | Command output |
| F25 | E3 measurement of c, c_o | QNX | telemetry fields `c_max_ns` | `ClockCycles` | — | Not started | Storm run | Telemetry dump; recomputed I(R) |
| F26 | E9 IST affinity | QNX | — | `pidin` | — | Not started | Observe | `pidin` output |

## RC2 features (build 29)
Current statuses for both RC1 and RC2 features are in `REQUIREMENTS_TRACEABILITY.md` (RC2 section).

| # | Feature | Source files | Status | Test | Evidence |
|---|---|---|---|---|---|
| F27 | Persistent ledger (A/B, CRC-32, restore as orphans, adopt, sweep) | `ledger/irqf_ledger_store.{h,c}`, `qnx/irqf_ledgerd.c` | REAL_HARDWARE_TESTED (no reboot) | `tests/hw/rc2_ledger_persistence.sh` L1–L13 | `evidence/rc2/FINAL_ledger_persistence_build29.txt` |
| F28 | `irqf-supervisor` (guard supervision, orphan stop, bounded restart) | `supervisor/*`, `guard/irqf_guard.c -S` | REAL_HARDWARE_TESTED | `tests/hw/rc2_supervisor.sh` S0–S10 | `FINAL_supervisor_build29.txt` |
| F29 | pty bridge with termios → PL011 | `qnx/irqf_pty.c`, `uart/pl011.c` format API | REAL_HARDWARE_TESTED (not io-char) | `tests/hw/rc2_pty_termios.sh` P1–P12 | `FINAL_pty_termios_build29.txt` |
| F30 | Governor overflow fixes G1–G3 | `core/irqf_fsm.c`, `core/irqf_bucket.c` | QNX_TESTED | `test_gov_rc2_*` | `native_build_29_deploy.txt` |
| F31 | D14 stranded-FIFO recovery and loopback self-test | `uart/pl011.c`, `qnx/irqf_drv.c`, `tools/pl011_clkprobe.c` | REAL_HARDWARE_TESTED | `tests/hw/rc2_d14_stranded_fifo.sh` | `FINAL_d14_stranded_fifo_build29.txt` |
| F32 | Timing statistics (n/min/mean/p50/p95/p99/max) | `core/irqf_stats.{h,c}`, driver | REAL_HARDWARE_TESTED | `tests/hw/rc2_timing.sh` C0–C5 | `FINAL_timing_build29_run2_harness_H2.txt` |
| F33 | Extended hardware/fault tests | — | REAL_HARDWARE_TESTED (loopback) | `tests/hw/rc2_hw_extended.sh` X1–X8 | `FINAL_hw_extended_build29.txt` |
| F14 | libio-char integration | — | **BLOCKED** (no library/header) | — | `P0_toolchain_and_iochar_investigation.txt` |
