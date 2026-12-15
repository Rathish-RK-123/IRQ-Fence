# Book → Implementation Traceability

| Knowledge | Implementation | File(s) | Verified by |
|---|---|---|---|
| K1 single driver owns hardware | HAL used only from the handler thread; `pl011_apply_imsc()` is the only IMSC writer (I3) | `uart/pl011.c`, `qnx/irqf_drv.c` | Code review; `test_pl011_fake`: QNX_TESTED (125/125); R1–R3 on hardware |
| K2 volatile MMIO | `volatile uint32_t *regs`; `PROT_NOCACHE` mapping | `uart/pl011.h`, `qnx/irqf_drv.c` | Code review |
| K3 polling first | Bring-up order: ID probe → loopback poll → interrupts | HARDWARE_ADAPTATION §5 | Not yet executed |
| K4 CRC-16 CCITT table | `irqf_crc16()` | `telemetry/irqf_record.c` | Python model check value 0x29B1 (executed); C test written |
| K5 verify stored data | Two-copy record, newest valid wins; corrupt → LATCHED | `telemetry/irqf_record.c`, `qnx/irqf_drv.c` | `test_record` + mirror tri-state test: QNX_TESTED; S2, S4 on hardware |
| K6 watchdog/liveness | Guard respawn with backoff; heartbeat (HAM) **not implemented** | `guard/irqf_guard.c` | Not executed |
| K7 short ISR, bounded work | Event-delivered IST; ≤32 bytes per pass | `uart/pl011.c` | Code review |
| K8 RMW races | No register shared between contexts | `uart/pl011.c` | Code review |
| K9 priority inversion | Pulses only, no mutex in IST path | `qnx/irqf_drv.c` | Code review |
| K10 bounded worst case | Token bucket T1 and budget check | `core/irqf_bucket.c`, `core/irqf_fsm.c` | Python model (executed): worst 44 ≤ 45 |
| K11 cross-compile | `build_qnx.ps1`, `Makefile.qnx` | `build/` | Blocked: no SDP |
| K13 ring buffer | `rxq` | `uart/pl011.h` | Code review |
| K22 do not remount | DEPLOYMENT_GUIDE uses `/data` only | `build/deploy.ps1` | Code review |

## RC1 traceability update (2026-12-15)

The rows above are kept as history; several statuses are now superseded.

| Knowledge | Implementation | Code | Verification |
|---|---|---|---|
| K6/K35 watchdog | Guard heartbeat (`-w`), escalation, false-latch avoidance | `guard/irqf_guard.c`, `qnx/irqf_drv.c` | H1, H2 on target (build 25) |
| K13/K30 ring, atomics | SPSC ring with C11 acquire/release | `uart/irqf_ring.c` | `test_ring_concurrent` (8 MiB, 0 wrong) on 4 cores |
| K31 priority inversion | FIFO default (D13 fix) | `qnx/irqf_drv.c` | S1L: contained in 6.43 ms under 4-core load |
| K32 state machine | FSM | `core/irqf_fsm.c` | 270 target tests; S1 |
| K34 tick | tau ≥ tick, measured lateness | `tools/irqf_timing.c` | TM |
| K36 checksum | Record CRC and fail-safe | `telemetry/irqf_record.c` | S4 |
| K37 lifecycle | Quiesce on shutdown and crash | `uart/pl011.c`, `qnx/irqf_drv.c` | S3/H1 (IMSC = 0) |
| K11 cross-compile | Superseded by native on-target build | `build/build_native.sh` | Build 25 |

## RC2 book traceability (build 29)

Full form, as the RC2 directive requires. Every row cites only pages actually read (BOOK_INVENTORY.md). Book abbreviations:
- **B3:** T. Noergaard, *Embedded Systems Architecture*, Newnes, 2005.
- **B5:** E. White, *Making Embedded Systems*, O'Reilly, 2011.

| ID | Book / author | Chapter | Page | Concept | Application to IRQ-Fence | Source file / design decision | Verification test (evidence) |
|---|---|---|---|---|---|---|---|
| K30 | B5, White | 5 | 114 | Data shared between interrupt context and a task is a critical section; only atomic changes are safe | Handler ↔ I/O threads share only C11 atomics and the seqlock | `uart/irqf_ring.c`, `telemetry/irqf_tele.c`, `qnx/irqf_dev.h` | `test_tele_concurrent` 518524 / 0 torn; `test_ring_concurrent` 8 MiB / 0 wrong (`native_build_29_deploy.txt`) |
| K31 | B5, White | 5 | 115 | Priority inversion | No mutex on the interrupt path; FIFO priority 20 above load (D13) | `qnx/irqf_drv.c`, DD-29 | C4: containment 6.34–6.36 ms under 4-core load (`FINAL_timing_build29_run2_harness_H2.txt`) |
| K32 | B5, White | 5 | 116–118 | Explicit state machines | Governor FSM; supervisor FSM | `core/irqf_fsm.c`, `supervisor/irqf_sup_fsm.c` | 395 unit tests incl. `test_sup_policy`; S1–S10 (`FINAL_supervisor_build29.txt`) |
| K33 | B5, White | 5 | 137 | Interrupts cost per-event overhead; design for it | Token bucket per pass; service cost measured | `core/irqf_bucket.c` | C2c: service p99 17.9 µs at maximum traffic, 0 quarantines |
| K34 | B5, White | 5 | 138 | The system tick limits time-based events | tau kept ≥ ¼ tick; containment understood as tick-bound; tick never changed | REAL_TIME_PERFORMANCE_RC2 §5 | C0: timers ~750 µs late; C3: 10 × 6.33–6.36 ms |
| K35 | B5, White | 5 | 143–144 | A watchdog serviced only where the whole loop proves progress | Driver heartbeat per loop pulse; guard heartbeat per supervise loop | `qnx/irqf_drv.c`, `guard/irqf_guard.c` | S4 (driver hang → SIGABRT), S6 (guard hang 1007 ms) |
| K36 | B5, White | 6 | 188–189 | Version and checksum stored data | Latch record CRC-16 ×2; **ledger record CRC-32, version, length, invariants** | `telemetry/irqf_record.c`, `ledger/irqf_ledger_store.c` | X7 (reason 6); `test_ledger_store_codec`; L9, L10 |
| K37 | B3, Noergaard | 8 | 315–316 | Interrupt-driver duties: startup, shutdown, enable, disable, service; level vs edge | Quiesce on stop and crash; source off on containment (level-sensitive line) | `uart/pl011.c`, `qnx/irqf_drv.c` | S2 (IMSC = 0 after crash); C3 containment pass ≤ 1.4 µs |
| K38 | B3, Noergaard | 8 | 319 | Priority-based interrupt schemes | IST at a fixed real-time priority | DD-29 | C4, C5 |
| K39 | B5, White | 6 | 183 | Power-of-two buffers avoid modulo in interrupt context | Masked ring indices, size asserted | `uart/irqf_ring.c` (`_Static_assert`) | Compiles only if the size is a power of two; `test_ring_basic` |
| K40 | B5, White | 6 | 182 | `(w - r) & (size-1)` is correct across wrap | Free-running u32 indices; `h - t` = fill level | `uart/irqf_ring.c` | `test_ring_basic` (wrap, exactly-one-free); `test_ring_concurrent` |
| K41 | B5, White | 6 | 183 | Atomic index store; choose reject vs drop-old when full | `put` rejects the excess; TX back-pressure, RX drop **counted** | `uart/irqf_ring.c`, `qnx/irqf_pty.c` | X4: 65536 = 59392 + 2043 + 5 + 4096, accounting CLOSED (`FINAL_hw_extended_build29.txt`) |
| K42 | B5, White | 7 | 210 | Never destroy the only good copy before the new one is complete | Ledger `.tmp` + fsync + rename + dir fsync, A/B slots | `ledger/irqf_ledger_store.c` | `test_ledger_store_files`; L9, L10, L12 (`FINAL_ledger_persistence_build29.txt`) |
| K43 | B5, White | 10 | 295–296 | A watchdog must keep being serviced through idle/sleep states | Guard beats while sleeping in back-off; the supervisor detects only real stops | `guard/irqf_guard.c` (`sleep_beating`), `supervisor/irqf_supervisor.c` | S7: back-off up to 799 ms with no false GUARD HANG; S6: real SIGSTOP detected at 1007 ms |
| K44 | B5, White | 6 | 185 | Hardware FIFOs: check status before trusting data movement | BUSY handling, D14 flush, loopback self-test at start and probe | `uart/pl011.c`, `qnx/irqf_drv.c`, `tools/pl011_clkprobe.c` | `rc2_d14_stranded_fifo.sh`: build 25 stuck, build 29 recovers (`FINAL_d14_stranded_fifo_build29.txt`) |
| K45 | B5, White | 10 | 295 | Interrupts can arrive while handlers run; re-check before sleeping | One-FIFO drain per pass; level re-delivery counted by the governor | `qnx/irqf_drv.c`, `core/irqf_fsm.c` | C3: unmask → re-delivery median 1.1 µs in a storm; containment after 8 holds |
