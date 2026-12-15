# Requirements Traceability

This table supersedes the "Status" column of FEATURE_TRACEABILITY.md. Evidence paths are relative to `evidence/`. Statuses are cumulative: each status implies the ones before it.

Status vocabulary:
- DESIGNED
- IMPLEMENTED
- HOST_COMPILED
- HOST_TESTED
- QNX_COMPILED
- DEPLOYED_TO_PI
- EXECUTED_ON_QNX
- QNX_TESTED
- REAL_HARDWARE_VERIFIED
- NOT_IMPLEMENTED
- BLOCKED

Notes on the vocabulary:
- **HOST_COMPILED / HOST_TESTED:** there is still no C compiler on the Windows host. HOST_TESTED here means the Python model only.
- **QNX_COMPILED:** everything was compiled *natively on the Pi* by QNX clang 22.1.8 with `-Werror`.
- **QNX_TESTED:** passed in `irqf-test-core` on the target (157/157, build 22) or in a target run.
- **REAL_HARDWARE_VERIFIED:** observed on the BCM2711 with real interrupts. Where the fault itself is synthetic, the status says so.

| Req | Source (proposal) | Implementation | Test (evidence) | Status |
|---|---|---|---|---|
| T1 pass bound | §1, §6 | `core/irqf_bucket.c` | H1; S1 run 1: storm held at ≈ 1/τ = 4000 passes/s | **REAL_HARDWARE_VERIFIED** (rate bound under a synthetic storm) |
| G2 no early token | §3 | bucket + `on_timer` | H2, H9; early=0 in all hardware runs | QNX_TESTED · EXECUTED_ON_QNX |
| T2 quarantine → backoff → latch | §1, §3 | `core/irqf_fsm.c` (DD-04r) | S1 (`hw/FINAL_regression_set_6.txt`) | **REAL_HARDWARE_VERIFIED** (synthetic stuck source): contained in 6.4–7.0 ms, 5 strikes → LATCHED |
| E1 quarantine ≤ 10 ms | §7 | same | S1 | **REAL_HARDWARE_VERIFIED** (synthetic): 6.43–7.01 ms |
| Backoff 100 ms → 5 s | §3 | `backoff_for()` (DD-05) | S1 transitions: probes at +100/+200/+400/+800 ms (+ trial + ≤ 1 ms tick) | **REAL_HARDWARE_VERIFIED** |
| Clean timer 60 s | §3 | `clean_check()` | H5 | QNX_TESTED (not run for 60 s on hardware) |
| N1 stale timers | §3 | `on_timer` (DD-06) | H9; stale=0, early=0 in all runs | QNX_TESTED · EXECUTED_ON_QNX |
| U1 mask pairing | §4 | `kmask` | H3, H8; u1_viol=0 in every hardware run | **REAL_HARDWARE_VERIFIED** (counter-based) |
| I5 sentinel 50 ms | §4 | `on_sentinel` + periodic timer | R1: 60 sentinel passes in 3 s on a quiet line, no false quarantine | **REAL_HARDWARE_VERIFIED** |
| I3 single register owner | §4 | `pl011_apply_imsc` | H16 (fake registers) | QNX_TESTED |
| G4 start-up order | §4 | `irqf_drv.c main()` | R1: attach `-NX--` while masked; ARMED only after setup | **REAL_HARDWARE_VERIFIED** |
| I1 evidence-gated crash latch | §4 | phase byte, `irqf_guard.c` | S3 (a) and (b) | **REAL_HARDWARE_VERIFIED** (synthetic crashes) |
| Crash leaves the source quiet | §4 (G4 spirit) | fatal-signal handler, IMSC = 0 (DD-26) | L3 baseline vs fix; set 5 | **REAL_HARDWARE_VERIFIED** (synthetic SIGSEGV) |
| Latch record, 2 CRC copies | §2 | `irqf_record.c` | H13; S2 | QNX_TESTED · EXECUTED_ON_QNX |
| Corrupt record → LATCHED | §2 | `irqf_mirror_read` tri-state + driver (D5) | mirror test in T1; S4 | **REAL_HARDWARE_VERIFIED** (synthetic corruption) |
| Disk mirror tmp+fsync+rename | §2 | `irqf_mirror.c` | S2; **E10 across a real (unplanned) power loss** (`recovery/E10_real_reboot_latch_survival.txt`) | **REAL_HARDWARE_VERIFIED** for records written before power loss; a cut *during* a write is not tested |
| Seqlock telemetry 104 B | §2 | `irqf_tele.c` (race-free atomic words, DD-23) | H14; stress test 1 writer + 3 readers, 0 torn; `od` mid-run | QNX_TESTED · EXECUTED_ON_QNX |
| T3 / I2 ledger admission | §1, §4 | `irqf_ledger.c`; driver `-l` admits before attaching (DD-28) | H15; I2 run: the second driver is refused before attaching | **REAL_HARDWARE_VERIFIED** (integration on vector 153) |
| Ledger resource manager | §2 | `qnx/irqf_ledgerd.c` + `ledger/irqf_ledger_proto.c` at `/dev/irqf/ledger` | E8 (`qnx_test/E8_ledgerd_on_target.txt`) | **QNX_TESTED**: admit/refuse/ownership/release on close and on client SIGKILL |
| Start-up budget check | §6 | `irqf_budget_check` | H12 | QNX_TESTED. Measured `c` ≤ 7 µs is far below the assumed 30 µs |
| SCHED_SPORADIC 2/10 ms | §2 | `irqf_drv.c` | the kernel accepts the policy (printed at start) | EXECUTED_ON_QNX. Budget exhaustion is not observed (E5 open) |
| Runmask (`-C`) | §2 | `ThreadCtl(_NTO_TCTL_RUNMASK)` | — | QNX_COMPILED (not exercised) |
| T4 guard respawn + back-off | §1 | `irqf_guard.c` | S3 | QNX_TESTED · REAL_HARDWARE_VERIFIED (synthetic crashes) |
| Guard writes the mirror (L-09) | §2 | `irqf_guard.c -m` | S3: mirror shows crashes=3, reason 5 | **REAL_HARDWARE_VERIFIED** |
| I4 HAM heartbeat | §4 | — | E7 | **BLOCKED** by the image: no `ham`, `libham` or `<ha/ham.h>` (`pi/recon_5_ham_iochar_resmgr.txt`). `irqf-guard` covers respawn |
| io-char `/dev/ser9` | §2 | — | E4 | **BLOCKED** by the image: no `sys/iochar.h` or `libio-char` |
| Least privilege (E11) | §5 | `procmgr_ability` deny SPAWN/FORK/PATHSPACE (result checked) | R1 final: "abilities SPAWN, FORK, PATHSPACE denied and locked" | EXECUTED_ON_QNX (the call returned EOK); a denied spawn was not attempted |
| Pi 4 HAL (adaptation) | — | `uart/pl011.c` | H16, R1, R2, R3 | **REAL_HARDWARE_VERIFIED** (internal loopback) |
| Synthetic stuck source | E1 (edu) | `-DIRQF_TEST -L -x` | S1 | **REAL_HARDWARE_VERIFIED** (it *is* the synthetic fault) |
| Q1 build | §8 | `build/build_native.sh` (on target) | `qnx_build/native_build_22_final.txt` | QNX_COMPILED · DEPLOYED_TO_PI. `qcc` cross-build from Windows: BLOCKED (no SDP on the host) |

## RC1 status update (build 25)

| Requirement area | Implementation | Verification | Status |
|---|---|---|---|
| Storm containment (mask + source off) | FSM + PL011 | S1 ×3, S1L ×3 under load | REAL_HARDWARE_INTERRUPT_VERIFIED (synthetic storm) |
| Persistent latch, fail safe | record + mirror | S2, S4 | QNX_TESTED |
| Recovery (probe, RESET) | FSM | S2 | QNX_TESTED |
| Supervision | `irqf-guard` + heartbeat | S3, H1, H2 | QNX_TESTED; HAM BLOCKED |
| Interrupt-budget admission | ledger + `irqf-ledgerd` | I2 | QNX_TESTED |
| Client I/O | `/dev/ser9` | C1 | REAL_UART_VERIFIED (loopback); io-char NOT_IMPLEMENTED |
| Least privilege | abilities + `-u` | U1, I2 | QNX_TESTED |
| Bounded timing | bucket, FIFO default | REAL_TIME_ANALYSIS, TM | QNX_TESTED (measured) |
| Source/binary integrity | `rebuild_deploy_native.sh` manifest | release MANIFEST | Verified for build 25 |
## RC2 status (build 29, 2026-12-15)

RC2 status vocabulary, as the RC2 directive requires: DESIGNED, IMPLEMENTED, COMPILED, DEPLOYED, QNX_TESTED, REAL_HARDWARE_TESTED, PARTIALLY_IMPLEMENTED, BLOCKED, NOT_IMPLEMENTED.
- "REAL_HARDWARE_TESTED" means executed on the BCM2711 with real interrupts on PL011 UART2 in **internal loopback**. No external wiring was used.
- Evidence paths are under `evidence/rc2/`.

| Req | Requirement | Implementation | Test (evidence) | RC2 status |
|---|---|---|---|---|
| R2-1 | Ledger survives an `irqf-ledgerd` restart | `ledger/irqf_ledger_store.c`, `qnx/irqf_ledgerd.c` | L1–L13 (`FINAL_ledger_persistence_build29.txt`); 3 unit tests | **REAL_HARDWARE_TESTED** (process restart) |
| R2-2 | Corrupt or truncated ledger never accepted; fall back or start EMPTY | decode validation, A/B slots | L9, L10, L12; `test_ledger_store_codec/files` | **QNX_TESTED** |
| R2-3 | No double admission after restart | orphan restore + adoption + pid checks + sweep | L3, L4, L5, L7, L7b, L13 | **REAL_HARDWARE_TESTED** |
| R2-4 | Ledger survives a **reboot** / power cut during a save | boot id rejects other-boot records (design) | L11 (*simulated* boot id only) | **PARTIALLY_IMPLEMENTED**: reboot not tested (approval) |
| R2-5 | Supervisor detects guard exit, crash and hang | `supervisor/irqf_supervisor.c`, `/irqf.sup` heartbeat | S5, S6 (`FINAL_supervisor_build29.txt`) | **REAL_HARDWARE_TESTED** |
| R2-6 | Safe guard restart (orphaned driver stopped first; bounded back-off; give-up) | `irqf_sup_fsm.c`, `stop_orphan()` | S5, S7, S8, S10; `test_sup_policy` | **REAL_HARDWARE_TESTED** |
| R2-7 | Device evidence kept separate from process evidence | only driver and guard write the record | S2, S3, S9, X8 | **REAL_HARDWARE_TESTED** |
| R2-8 | Supervisor itself supervised | — | — | **NOT_IMPLEMENTED** (no HAM; startup scripts must not be modified) |
| R2-9 | Native io-char serial driver | — | P0 investigation | **BLOCKED**: no `libio-char` / `<sys/iochar.h>` on the image (IOCHAR_INTEGRATION §2) |
| R2-10 | tty access with termios to the fenced UART | `qnx/irqf_pty.c` (pty bridge through system devc-pty), `pl011_set_format` | P1–P12, X1–X4 | **REAL_HARDWARE_TESTED**: not io-char equivalence |
| R2-11 | Governor arithmetic is overflow-safe (G1–G3) | `core/irqf_fsm.c`, `core/irqf_bucket.c` | `test_gov_rc2_overflow`, `test_gov_rc2_late_and_stale` | **QNX_TESTED** |
| R2-12 | Start-up survives a stranded TX FIFO (D14) | `pl011_setup` flush, loopback self-test | D14-0..4 (`FINAL_d14_stranded_fifo_build29.txt`) | **REAL_HARDWARE_TESTED** |
| R2-13 | Concurrency: seqlock, SPSC ring and config word are race-free under C11 | atomics, acquire/release | stress tests (518524 / 0 torn; 8 MiB / 0 wrong); CONCURRENCY doc | **QNX_TESTED** (stress tests + argument; no TSan: BLOCKED by toolchain) |
| R2-14 | Static analysis and hardening | — | `FINAL_static_analysis_build29_source.txt` (44 analyses / 0 warnings); stack protector 395/0 | **QNX_TESTED**; FORTIFY **BLOCKED** (header defect) |
| R2-15 | Timing distributions for 5 conditions; delivery separated from execution | `core/irqf_stats.c`, driver stats | C0–C5 (`FINAL_timing_build29_run2_harness_H2.txt`) | **REAL_HARDWARE_TESTED** (user space) |
| R2-16 | Kernel interrupt latency | — | — | **BLOCKED**: no trace decoder on the image |
| R2-17 | Containment under 4-core load | FIFO prio 20 | C4: 5 × 6.34–6.36 ms | **REAL_HARDWARE_TESTED** |
| R2-18 | Extended hardware tests: long transfer, sizes, bursts, overflow, no false positives, repeated latch, corrupt mirror, guard death mid-storm | test scripts | X1–X8 (`FINAL_hw_extended_build29.txt`) | **REAL_HARDWARE_TESTED** (loopback) |
| R2-19 | External UART wiring / line faults | — | — | **BLOCKED** pending approval (pin mux, wiring) |
| R2-20 | RC1 behaviour preserved | — | Entire RC1 suite PASS on build 29 (`FINAL_regression_rc1_suite_build29.txt`) | **REAL_HARDWARE_TESTED** |
| R2-21 | Strict build; failed build stops deploy; previous binaries retained | `build/rebuild_deploy_native.sh` | builds 26–29, `bin_prev/` | **DEPLOYED** |
| R2-22 | QNX 8.0.5 validation | — | — | **BLOCKED**: 8.0.0 is installed |
| R2-23 | SDP cross-build (`Makefile.qnx`) | updated | — | **IMPLEMENTED**, not COMPILED (no SDP) |
