# Test Results

All results below were produced by commands whose raw output is kept unedited under `evidence/`. Where a note was added to an evidence file after capture, it sits below the raw output and is marked as added. Each test has exactly one class (see TEST_PLAN.md).

**Target:** Raspberry Pi 4B, `uname`: *QNX qnxpi 8.0.0 2026/06/05 RaspberryPi4B aarch64le*. The kernel reports **8.0.0**, not 8.0.5; this is recorded as observed.
**Toolchain:** native on the target, `/system/bin/gcc` = QNX clang 22.1.8, `-std=c11 -D_QNX_SOURCE -O2 -g -Wall -Wextra -Werror`.
**Final deployed binaries** (build 18; cksum / bytes), from `evidence/hw/FINAL_regression_set_4.txt`. Build 18 has the same code as build 16: only comments differ, and clang's DWARF 5 source MD5 changes the cksum.

| Binary | cksum | Size |
|---|---|---|
| `devc-irqf` | 1947644636 | 91536 |
| `devc-irqf-test` (`-DIRQF_TEST`) | 1017320440 | 96984 |
| `irqf-guard` | 882470583 | 38376 |
| `irqf-test-core` | 1600909675 | 107056 |

The Pi's `BootTime` stayed at *Dec 14 14:21:50 UTC 2026* across every run: no reboot happened. After every hardware run, vector 0x99 had 0 owners and the console (`devc-serminiuart`, vector 0x7d) was still attached.

## RC2. Final results on build 29 (deployed 2026-12-15T02:09:08Z), `evidence/rc2/`

Build 29 binaries (sha256, as deployed in `/data/IRQ-Fence/bin`; `native_build_29_deploy.txt`):

| Binary | sha256 | Bytes |
|---|---|---|
| devc-irqf | 81a5faa72a133d89b7fdce2650844c1ae745caafd46eef2c1fe356652ae3571b | 181360 |
| devc-irqf-test | 894379911c9d7c8e56950a70754e63400760240c3d3222e35c2e2a4a95a9b93b | 183536 |
| irqf-guard | e401d925d79d4c1c228f7d3c128a0da3697a242635bd36f914ab05c3941b5f6d | 62352 |
| irqf-ledgerd | 4ca8fa83a3de7e589c8b48f3aab13b8b9be978d19a7fad1c67dca0e2cc41f373 | 95456 |
| irqf-supervisor | fc5738be0babb6562514c4b5d725143d0c9188e3907a1bb7c6abb9d2b2024fab | 38608 |
| irqf-test-core | 05202a3989b5eea0b8b5d727e73f8aa663d1b5595fb474b5ffee07802a4c85de | 219376 |
| irqf-timing | 79bab55ff2e67c5c6c7907766f3b8c811e5ee8c6aa82c0eed4f51f7573269ba3 | 23528 |
| pl011-clkprobe | 1326139ae4eca7460348ec101424008336f908cb0c62be90c627226c35b8afe6 | 20288 |
| pl011-peek | e319434f6c6de8cb2a329f24cb30336744ca715194b1a4ad3a9f815242741210 | 13640 |

| Suite (script) | Evidence | Result |
|---|---|---|
| Unit tests `irqf-test-core` | `native_build_29_deploy.txt` | **395 passed, 0 failed** (RC1: 270); seqlock 518524 / 0 torn; ring 8 MiB / 0 wrong |
| RC1 regression suite (`regression_rc1.sh`, root-visible stray check) | `FINAL_regression_rc1_suite_build29.txt` | **All PASS** (T1, R1–R3, S1, S1L, S2, S3, S4, H1, H2, I2, U1, C1, V1) |
| Ledger persistence L1–L13 | `FINAL_ledger_persistence_build29.txt` | **All PASS** (LEDGER_PERSISTENCE §3.2) |
| Supervisor S0–S10 | `FINAL_supervisor_build29.txt` | **All PASS** (SUPERVISOR_DESIGN §4.2) |
| pty/termios P1–P12 | `FINAL_pty_termios_build29.txt` | **All PASS** (IOCHAR_INTEGRATION §4); P12 shows 6 bytes lost (L-43) |
| D14 stranded FIFO D14-0..4 | `FINAL_d14_stranded_fifo_build29.txt` | Build 25 stuck ("stayed BUSY"); build 29 recovers; self-test 84.5 µs ×5 |
| Timing C0–C5 (run 2, harness H2) | `FINAL_timing_build29_run2_harness_H2.txt` | REAL_TIME_PERFORMANCE_RC2 §3; every case exit 0 except C2b, an intended refusal (exit 2) |
| Extended hardware X1–X8 | `FINAL_hw_extended_build29.txt` | **All PASS**; X4 accounting CLOSED |
| Static analysis, every source | `FINAL_static_analysis_build29_source.txt` | 44 analyses, **0 warnings** |

Kept, not superseded: `P1_ledger_persistence_run1.txt` (build 26, **D14 failure in L13**), `P1_…run2_build27`, `P2_…build27`, `P3_…build28`, `P6_…build28`, `P7_…build28`, `FINAL_timing_build29.txt` (run 1, with the invalid C2b case whose refusal was hidden by the filter: harness defect H2).

### RC2 defects found
- **Product defects:** D14 (stranded TX FIFO), G1–G3 (overflow), G4 (`atoi`), and 5 static-analysis findings. All fixed with tests.
- **Harness defects:** H1 (`pidin` visibility as qnxuser), H2 (timing filter hid the exit code and error), the ledger-script pipeline subshell, and the X4 accounting off by 5 (`held` counter added). All fixed.

## RC1. Final regression on build 25 (deployed), `evidence/rc1/FINAL_regression_rc1_build25.txt`

Script: `tests/hw/regression_rc1.sh`, run unfiltered on the Pi (QNX 8.0.0) on 2026-12-15. Classes: QTS = QNX_TARGET_SOFTWARE_TEST, RHI = REAL_HARDWARE_INTERRUPT_TEST, RUA = REAL_UART_HARDWARE_TEST (PL011 internal loopback), SFI = SYNTHETIC_FAULT_INJECTION. Before and after: 0x99 had 0 owners and the console stayed on 0x7d; 0 stray processes; script exit 0.

| Test | Class | Result | Key numbers |
|---|---|---|---|
| T1 core suite | QTS | **PASS** | 270 passed, 0 failed; seqlock 608,140 snapshots / 0 torn; ring 8,388,608 B / 0 wrong |
| R1 attach/stop | RHI | **PASS** | SCHED_FIFO 20; 0x99 attached EXCLUSIVE, released on exit |
| R2 legit 8 B/50 ms | RHI, RUA | **PASS** | 199 IRQs, 0 holds, 0 quarantines, u1_viol 0 |
| R3 legit 32 B/50 ms | RHI, RUA | **PASS** | 400 IRQs, 0 holds, 0 quarantines |
| S1 stuck source ×3 | SFI on RHI | **PASS** | contained 6.424 / 6.414 / 6.435 ms; persisted 28.7–30.2 ms; 5 strikes → LATCHED |
| S1L under 4-core load ×3 (D13 regression) | SFI | **PASS** | FIFO: contained 6.434 / 6.428 / 6.439 ms; lateness max 960–972 µs. `-S 11`: 6.431 ms |
| S2 latch survives restart + RESET | SFI | **PASS** | mirror only → state=LATCHED; SIGHUP → PROBING at +1066.7 ms → ARMED at +1129.8 ms |
| S3 3 crashes in SERVICE | SFI | **PASS** | signal 11 ×3 → LATCHED, reason 5; IMSC = 0 |
| S4 corrupt mirror | SFI | **PASS** | "latch record CORRUPT", starts LATCHED, reason 6 |
| H1 hang in SERVICE | SFI | **PASS** | no heartbeat 1007–1008 ms → SIGABRT ×3 → LATCHED; IMSC = 0 |
| H2 SIGSTOP while IDLE | SFI | **PASS** | SIGABRT ignored → SIGKILL → driver fault (not evidence); no record written |
| I2 ledger admission | RHI, QTS | **PASS** | ledgerd as uid 1000; id=1, 160,000 ppm on cpu1; second driver refused (EBUSY); released on exit |
| U1 least privilege | RHI, RUA | **PASS** | uid/gid 1000 with traffic (80 IRQs, 0 viol); storm contained as uid 1000 in 6.439 ms |
| C1 `/dev/ser9` | RUA | **PASS** | blocking read woken by write ("hello-irqfence"); 2930 B identical; SIGINT unblock rc 130; node removed on stop. `stty`: Not a terminal device (expected, L-29) |
| V1 option validation | QTS | **PASS** | 8/8 invalid sets refused with rc 2 and a specific message |
| TM timer characterisation | QTS | measured | ClockPeriod 1,000,000 ns; one-shot 250 µs: mean 749.7 µs (precise) vs 749.5 µs (tick) |

### Failed run preserved: D13 (build 24)

`evidence/rc1/T_load_defect_full_output.txt`: with the old SCHED_SPORADIC 20/8 default under 4-core load, **0 quarantines in 3 s** and timer lateness of 10.75 ms. This was fixed in build 25 (DD-29) and verified by S1L above. The failed run is kept.

### Build 24 hardware validation (D1–D7), superseded by the rows above but kept

`evidence/rc1/D1_dev_ser9_datapath.txt`, `D3_D7_privilege_hang_timer_validation.txt` (annotated: the D1 T4 stty attempt was invalid, D2 behaviour was by design, D5 expected no record).

## 0. Post-recovery final state (build 22 = deployed), `evidence/hw/FINAL_regression_set_6.txt` (build 21: `FINAL_regression_set_5.txt`, same results)

The Pi lost power after build 18 (see RECOVERY_REPORT.md). Every copy survived intact, and work continued with build 19 (audit fixes), 20 (ledger resource manager), 21 (driver ledger admission) and 22 (comment-only re-sync; the driver and guard binaries are byte-identical to build 21). **These binaries supersede the build 18 table below.** The build 18 results stay valid for build 18 only.

| Binary | cksum | Size |
|---|---|---|
| `devc-irqf` | 2367705201 | 99624 |
| `devc-irqf-test` | 3981966268 | 100752 |
| `irqf-guard` | 2549520652 | 38552 |
| `irqf-ledgerd` | 3878621412 | 64864 |
| `irqf-test-core` | 4168185313 | 132864 |

| ID | Class | Result (build 21) |
|---|---|---|
| T1 | QNX_TARGET_SOFTWARE_TEST | **157 passed, 0 failed**, incl. a seqlock stress test (1 writer + 3 readers on 4 cores: 654,038 snapshots in set 6, 0 torn or backwards) and the E8 protocol tests |
| R1 / R2 / R3 | REAL_HARDWARE_INTERRUPT_TEST / REAL_UART_HARDWARE_TEST | PASS: same counts as before (0 / 199 / 398 IRQs, 0 holds, 0 quarantines, u1_viol 0) |
| S1 | SYNTHETIC_FAULT_INJECTION | PASS: contained **6.42–7.01 ms** (sets 5 and 6), LATCHED at strike 5 |
| S2, S4 | SYNTHETIC_FAULT_INJECTION | PASS |
| S3 + L3 | SYNTHETIC_FAULT_INJECTION | PASS: 3 SERVICE deaths → LATCHED, and **IMSC = 0 after the crashes** (build 18 left 0x450: `L3_crash_leaves_source_baseline.txt`; fix shown in `L3_crash_quiesce_fixed.txt`) |
| E8 | QNX_TARGET_SOFTWARE_TEST | PASS (`evidence/qnx_test/E8_ledgerd_on_target.txt`, `_step6_rerun.txt`): admit, refuse with EBUSY and nothing changed, ownership (ENOENT), parse errors (EINVAL), release on close, **release when the client is SIGKILLed** |
| I2 | REAL_HARDWARE_INTERRUPT_TEST | PASS: the driver admits 16 % on cpu1 before attaching; a second driver is **refused by the ledger before attaching**; the budget returns to 0 when the driver exits (`I2_driver_ledger_admission.txt` + set 5) |
| E10 (unplanned power loss; not a controlled reboot test) | SYNTHETIC_FAULT_INJECTION | PASS after the **unplanned power loss**: latched records started LATCHED (reasons 1 and 5), the junk record failed safe, the cleared record started ARMED; no record was modified (`evidence/recovery/E10_real_reboot_latch_survival.txt`) |

Test-script errors in this phase, kept and annotated in the evidence:
- E8 step 6 read at EOF and printed nothing; a re-run is provided.
- The first I2 script hung on a bare `wait` that included the backgrounded daemon. Claude stopped that daemon by pid.
## 1. Pre-power-loss final regression set (build 18), `evidence/hw/FINAL_regression_set_4.txt` (same results in `FINAL_regression_set_3.txt` for build 16)

| ID | Class | Result | Key numbers |
|---|---|---|---|
| T1 | QNX_TARGET_SOFTWARE_TEST | **PASS** | `irqf-test-core`: **125 passed, 0 failed** |
| R1 | REAL_HARDWARE_INTERRUPT_TEST | **PASS** | vector 0x99 attached `-NX--` (exclusive); irqs=0, sentinel=61 in 3 s, no quarantine, u1_viol=0; `abilities SPAWN, FORK, PATHSPACE denied and locked` |
| R2 | REAL_UART_HARDWARE_TEST | **PASS** | 8 B / 50 ms, 10 s: irqs=199, holds=0, quarantines=0, rx=1592/tx=1600 (last 8 bytes sent at the stop tick), u1_viol=0 |
| R3 | REAL_UART_HARDWARE_TEST | **PASS** | 32 B / 50 ms, 10 s: irqs=398, holds=0, quarantines=0, rx=6368/tx=6400, u1_viol=0 |
| S1 | SYNTHETIC_FAULT_INJECTION | **PASS** | stuck TX source **contained 6.43–6.88 ms** after its first IRQ (6.43–6.91 ms across sets 3 and 4) (E1 target ≤ 10 ms); 5 quarantines → LATCHED; backoff 100/200/400/800 ms; u1_viol=0 |
| S2 | SYNTHETIC_FAULT_INJECTION | **PASS** | shm deleted, mirror only → starts LATCHED (strikes 5, irqs 0); SIGHUP → PROBING → ARMED, strikes cleared |
| S3 | SYNTHETIC_FAULT_INJECTION | **PASS** | 3 SIGSEGVs inside SERVICE → "DEVICE EVIDENCE" ×3 → LATCHED; 4th spawn starts LATCHED, reason 5 (CRASHES), crashes=3 |

S4 is in the same final set; its first run (build 15) is `evidence/hw/S4_corrupt_mirror_failsafe.txt`:

| ID | Class | Result | Key numbers |
|---|---|---|---|
| S4 | SYNTHETIC_FAULT_INJECTION | **PASS** | blank shm + junk mirror → LATCHED reason 6 (RECORD_CORRUPT); truncated mirror → same; no record → ARMED (control); latched restart keeps reason 1 |
| S3b | SYNTHETIC_FAULT_INJECTION | **PASS** (build 12) | `evidence/hw/S3_guard_crash_evidence.txt` (b): external SIGSEGV while IDLE → "driver fault", restarted, nothing counted, no record written |

## 2. Measurements (E3, partial). Measured on the target, not assumed

From S1/R1/R2/R3 on the final binaries:

| Quantity | Measured | Proposal assumption |
|---|---|---|
| Service pass cost `c` (PL011 `pl011_service`, incl. bounded RX drain) | mean 0.6–2.5 µs, max 7.0 µs | 30 µs |
| Kernel re-delivery: `InterruptUnmask` → next IRQ pulse received, **stuck source** (line re-asserts at once) | mean 25 µs, min 1.1 µs, max 606 µs; 126 of 150 < 10 µs | — |
| One-shot timer lateness (pulse receipt − armed deadline), `TIMER_PRECISE` accepted | mean 0.71 ms, max 0.99–1.0 ms (all 39 in 0.1–1 ms) | timer at τ = 250 µs |
| Latch persistence: shm record + mirror (tmp, fsync, rename, dir fsync) on the SD card | mean 23.6 ms, max 35 ms | — |
| System clock period (`ClockPeriod`) | 1 000 000 ns | — |

Notes:
- The re-delivery figure for R2/R3 (≈ 0.97 ms / 1.38 ms) is the spacing of the loopback data itself, not a latency. Only the stuck-source figure measures latency.
- `c_o` (pulse and dispatch overhead) is not separated from `c`.

## 3. History. Every run, including failures

### 3.1 Python model (HOST_TEST, model; verifies the algorithm, not the C code)
| Evidence | Result |
|---|---|
| `evidence/host/model_run_1_harness_bug.txt` | 1 FAIL: harness measured backoff from the wrong instant. Fixed in the model and in the C test |
| `evidence/host/model_run_2.txt` | 15/15 PASS |
| `evidence/host/model_run_3.txt` | 16/16 PASS after DD-04r (adds the 1 ms-tick stuck-source case: quarantine at 7.150 ms) |

### 3.2 C test suite on the target (QNX_TARGET_SOFTWARE_TEST)
| Evidence | Result |
|---|---|
| first capture `test_core_run_1.txt` | **Empty** (PowerShell→ssh quoting). Deleted and re-captured; this was a capture error, not a test result |
| `evidence/qnx_test/test_core_qnx.txt` | 103 passed, 0 failed |
| `evidence/qnx_test/test_core_qnx_2.txt` | 106 passed, 0 failed (after the BCM PL011 HAL fixes) |
| `evidence/qnx_build/native_build_3_and_tests.txt` | 107 passed, 0 failed (IFLS fix) |
| `native_build_4` … `_14` | 113 passed, 0 failed (DD-04r regression test added) |
| `native_build_15`, `native_build_16_final_and_tests.txt`, `FINAL_regression_set_2/3.txt` | **125 passed, 0 failed** (mirror tri-state test added) |

Build note: the build before `S1_run8` **failed** (2 compile errors: `now_ns` used before its declaration). A `| tail` pipe hid the failure, so `S1_run8_event_timeline.txt` ran the previous binary. This is noted in that file. `rebuild_deploy_native.sh` now prints `BUILD_FAILED` and exits non-zero on any build error.

### 3.3 Hardware runs, in order
| Evidence | Class | Outcome |
|---|---|---|
| `evidence/pi/pl011_peek_1.txt` | (recon tool) | **SIGSEGV** (exit 139): read of PrimeCell ID at +0xFE0, outside the BCM2711's 0x200-byte PL011 block. Pi unaffected. Tool and HAL fixed |
| `evidence/pi/pl011_peek_2.txt` | (recon tool) | reset values of all 5 PL011s, read-only, in-block registers only |
| `evidence/hw/R1_attach_no_traffic.txt` | REAL_HARDWARE_INTERRUPT_TEST | **FAIL (safe)**: "no plausible PL011". IFLS resets to 0x492 on BCM2711, which failed the reserved-bit check. Probe fixed |
| `R1_attach_no_traffic_2.txt` | REAL_HARDWARE_INTERRUPT_TEST | PASS |
| `R2_loopback_traffic.txt` | REAL_UART_HARDWARE_TEST | PASS (old detector) |
| `S1_synthetic_stuck_source.txt` | SYNTHETIC_FAULT_INJECTION | **FAIL**: the storm was rate-bounded (≈ 4000 passes/s = 1/τ; 5999 holds in 6 s) but **never quarantined**. See §4 |
| `S1_synthetic_stuck_source_2.txt` | SYNTHETIC_FAULT_INJECTION | PASS after DD-04r: 5 quarantines → LATCHED, record written |
| `S1_synthetic_stuck_source_3.txt`, `S1_run4` … `run9` | SYNTHETIC_FAULT_INJECTION (diagnostic) | latency investigation: sporadic vs FIFO (no difference), re-delivery, timer lateness, event timeline |
| `S1_run10_containment.txt` | SYNTHETIC_FAULT_INJECTION | PASS, but containment instrumentation printed nothing (keyed on MASK; see note in file) |
| `S1_run11_containment.txt` | SYNTHETIC_FAULT_INJECTION | PASS: contained 6.41–6.85 ms |
| `S2_latch_persistence_and_reset.txt` | SYNTHETIC_FAULT_INJECTION | PASS, but showed `last_reason=7` (OPERATOR) on a latched restart: **defect**, fixed later (reason restore) |
| `S3_guard_crash_evidence.txt` | SYNTHETIC_FAULT_INJECTION | PASS (a) SERVICE deaths ×3 → LATCHED + mirror; (b) IDLE death → driver fault |
| `R1_final.txt`, `R2_final_g8.txt`, `R2_final_g32.txt`, `FINAL_regression_set.txt` | mixed | PASS (build 13/14) |
| `S4_corrupt_mirror_failsafe.txt` | SYNTHETIC_FAULT_INJECTION | PASS (build 15) |
| `FINAL_regression_set_2.txt` | mixed | PASS (build 15) |
| `FINAL_regression_set_3.txt` | mixed | PASS (build 16) |
| `native_build_17_script_check.txt` | build | identical cksums to build 16 (reproducible build) |
| `native_build_18_comment_only.txt`, `FINAL_regression_set_4.txt` | mixed | **PASS (build 18 = final deployed)** |

## 4. Defects found by testing on the real target (all fixed and re-verified)

| # | Found by | Defect | Fix |
|---|---|---|---|
| D1 | `pl011_peek_1` | PrimeCell ID read at +0xFE0 faults: BCM2711 PL011 blocks are 0x200 apart | Removed ID probe; in-block plausibility probe; page-aligned mapping (DD-15) |
| D2 | R1 attempt 1 | BCM2711 IFLS resets to 0x492 (bits 6–11 used); the probe treated them as reserved | 12-bit IFLS mask; setup preserves the upper bits (DD-16) |
| D3 | S1 run 1 | "k_defer **consecutive** holds" never fires on the target. 1 ms timer tick → the token timer fires ~0.7 ms late → ~3 tokens refill → token passes interleave every hold | Holds counted within a 20 ms window (DD-04r) |
| D4 | S2 | A latched restart reported reason OPERATOR, losing the diagnosis | The driver restores `rec.reason` |
| D5 | code review during S2/S3 | Blank shm + **corrupt mirror** (the post-reboot case) was read as "no record", so the line started **ARMED**: fail-open | `irqf_mirror_read` tri-state; corrupt → LATCHED reason 6 (S4) |
| D6 | review (L-09) | The guard did not write the crash count to the mirror, so a reboot forgot a crash-latch | The guard saves the mirror (`-m`); S3 shows the mirror with crashes=3 |
| D7 | S1 diagnostics | The "time to quarantine" first printed ~30–45 ms: it included SD fsync | Containment and persistence are now timed separately; containment happens first (MASK/SOURCE_OFF before LATCH_SAVE in the action loop) |
| D8 | C11 audit A1 (post-recovery) | Seqlock payload copied with `memcpy` while the writer writes: a data race (undefined behaviour in C11; old L-10) | Payload stored as 12 `_Atomic uint64_t` words, relaxed; Boehm ordering; lock-free asserted at compile time (DD-23). Stress test: 0 torn |
| D9 | audit A2 | Shared phase byte was `volatile`, which gives no inter-process ordering | `_Atomic uint8_t`, release store / acquire load; layout pinned by `_Static_assert` (DD-24) |
| D10 | audit A3 | Lazy CRC table initialisation was an unsynchronised write to shared state | Bitwise CRC, no shared state (DD-25); check value 0x29B1 still passes |
| D11 | lifecycle audit L3 | A driver crash left the UART source enabled (measured IMSC 0x450) with no owner | Fatal-signal handler: one store IMSC = 0, then death by the same signal (DD-26). Measured IMSC 0 after a crash |
| D12 | lifecycle audit L1 | Error returns after `InterruptAttachEvent` (timer or setup failure) did not release the line explicitly | `pl011_source_off` + `InterruptDetach` on those paths |

## 5. Not tested / not verified
- Real external UART pins (all UART tests use the PL011 **internal** loopback: real interrupts, no pins).
- Reboot persistence (E10): observed once across an **unplanned** power loss (§0). No controlled reboot test was run, so reboot persistence is not claimed. A power cut *during* a mirror write is still untested.
- SCHED_SPORADIC budget enforcement (E5): the policy is accepted by the kernel, but exhaustion was never observed (the storm never used 2 ms per 10 ms).
- E7 HAM and E4 io-char `/dev/ser9`: blocked by the image. No `ham` binary, `libham` or headers; no `sys/iochar.h` or `libio-char` (`evidence/pi/recon_5_ham_iochar_resmgr.txt`). E8 is now implemented and tested (§0).
- Cross-compilation from Windows with `qcc` (Q1 as written): still blocked (no SDP on the host). Replaced by the native on-target build.
