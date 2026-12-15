# IRQ-Fence RC2: Engineering Report (build 29)

Date: 2026-12-15. Target: Raspberry Pi 4B (BCM2711, 4× Cortex-A72), **QNX 8.0.0** (8.0.5 not installed, so not claimed). Compiler: QNX clang 22.1.8, native on the target. All hardware results use PL011 UART2 in **internal loopback** on vector 153. No external wiring, no reboot and no system configuration change was made.

## 1. What RC2 delivers

| Phase | Deliverable | Result |
|---|---|---|
| 0 | `RC2_BASELINE.md` | RC1 verified intact (167/167, ZIP hash, deployed = RC1, source 36/36); RC1 binaries archived |
| 1 | Persistent ledger, `LEDGER_PERSISTENCE.md` | Implemented; L1–L13 pass on target |
| 2 | `irqf-supervisor`, `SUPERVISOR_DESIGN.md` | Implemented; S0–S10 pass on target |
| 3 | io-char investigation, `IOCHAR_INTEGRATION.md` | Native io-char **BLOCKED** (missing dependency named); pty bridge implemented and tested (P1–P12, X1–X4) |
| 4 | Governor audit, `GOVERNOR_AUDIT_RC2.md` | G1–G3 overflow defects + G4/G5 parsing + **D14 hardware defect**, each with a regression test |
| 5 | `CONCURRENCY_AND_MEMORY_SAFETY.md` | Seqlock/SPSC/config-word arguments; static analysis 44/0; stack protector 395/0; sanitizers/FORTIFY unavailable (documented) |
| 6 | `REAL_TIME_PERFORMANCE_RC2.md` | Distributions for idle, traffic, maximum traffic, storm, 4-core load and least privilege; tau re-evaluated (kept) |
| 7 | Extended hardware tests | X1–X8 pass; external wiring remains a pending gate |
| 8 | Book traceability | K39–K45 from B5 pages actually read (about 20 pages of B5 in total); full-form table |
| 9 | Traceability and limitations | RC2 sections in REQUIREMENTS / FEATURE traceability; L-36…L-49 |
| 10 | Builds 26–29 | Strict flags, full logs, failure stops deploy, `bin_prev/` kept for each |
| 11 | `release/IRQ-Fence-RC2/` + `.zip` | See §6 and `release/IRQ-Fence-RC2_VERIFICATION.txt` |

## 2. Code added or changed in RC2
- **New:**
  - `ledger/irqf_ledger_store.{h,c}`
  - `supervisor/irqf_sup.h`, `supervisor/irqf_sup_fsm.c`, `supervisor/irqf_supervisor.c`
  - `qnx/irqf_pty.c`
  - `core/irqf_stats.{h,c}`
  - `tools/pl011_clkprobe.c`
  - Six hardware scripts in `tests/hw/rc2_*.sh`
- **Changed:**
  - `qnx/irqf_ledgerd.c` (persistence, orphans, adopt, sweep)
  - `guard/irqf_guard.c` (`-S`, heartbeat during back-off, strict `-r`/`-w`)
  - `qnx/irqf_drv.c` (`-P`, CODE_CFG, self-test, stats, format re-apply after probe)
  - `qnx/irqf_dev.{h,c}`
  - `uart/pl011.{h,c}` (format API, D14 flush)
  - `core/irqf_fsm.c`, `core/irqf_bucket.c` (G1–G3)
  - `tests/test_core.c` (270 → **395** checks)
  - Build scripts and makefiles

## 3. Builds

| Build | Content | Previous binaries kept in | Result |
|---|---|---|---|
| 26 | First RC2 deploy (ledger, supervisor, pty, stats, G1–G3) | `bin_prev/20261215T014646Z` (= RC1 build 25) | 395/0, DEPLOY_OK |
| 27 | D14 fix + `pl011-clkprobe` | `bin_prev/20261215T015531Z` | 395/0, DEPLOY_OK |
| 28 | Stick-parity refusal | `bin_prev/20261215T020031Z` | 395/0, DEPLOY_OK |
| **29** | pty `held` counter (X4 accounting) — **RC2** | `bin_prev/20261215T020822Z` | 395/0, DEPLOY_OK |

RC1 is also archived in `bin_prev/RC1_build25_20261215T012431Z` and `/data/IRQ-Fence/release/RC1/`. All build logs, including the compiler output, are in `evidence/rc2/native_build_2x_deploy.txt`.

## 4. Defects found in RC2 (none hidden)

| Id | Kind | Found by | Status |
|---|---|---|---|
| D14 | **Hardware/driver**: stranded TX FIFO in a disabled PL011 keeps BUSY set; start-up refused | L13 in run 1 (`P1_ledger_persistence_run1.txt`, kept) | Fixed in build 27 (flush + self-test), regression `rc2_d14_stranded_fifo.sh`. The first stall's root cause was transient and is **not proven** (L-42) |
| G1–G3 | Arithmetic overflow in governor deadlines and budget | Audit | Fixed, unit tests |
| G4, G5 | Option parsing (`atoi`), analyser null path | Audit, analyser | Fixed |
| SA-1..5 | Leaks (supervisor, timing ×2), dead stores (tests) | `cc --analyze`, `scan-build` | Fixed; final pass 0 warnings |
| H1 | **Harness**: `pidin` as qnxuser hides root processes, so the stray checks were weak | Investigation | All scripts use `sudo -n pidin` |
| H2 | **Harness**: the timing filter hid an option refusal (C2b printed nothing) | Report review | `run()` prints the exit code and the full output on failure; run 2 recorded, run 1 kept |
| H3 | Harness: pipeline subshell lost the ledgerd pid | L-tests | Fixed |
| H4 | Harness: X4 accounting off by 5 (bytes held in the bridge not counted) | X4 | `held` counter (build 29); the accounting closes |

## 5. Scorecard

Completion percentages are judgements against the directive's deliverables and are backed by the evidence listed. An investigation is **not** counted as an implementation.
- **Feasible-only** excludes work that is impossible on this image or that needs approval the directive withholds: reboot or power cut, external wiring or pin mux, HAM, the io-char library, SDP cross-build, kernel trace decoding, sanitizers and FORTIFY.

| Workstream | Weight | Deliverables / implementation / compile / tests / evidence | Overall % | Feasible-only % |
|---|---|---|---|---|
| Persistent ledger and recovery | 20 % | Store + restore policy + adopt + sweep; compiled `-Werror`; 3 unit tests; L1–L13 on target incl. a real driver client (L13). Missing: reboot/power-cut test (approval), driver re-admission | 90 | 95 |
| Guard and supervisor resilience | 20 % | Supervisor + FSM; 10/10 required scenarios + X8; policy unit test. Missing: supervision of the supervisor (HAM absent, scripts frozen); the SIGKILL-orphan path never needed (0 kills) | 90 | 95 |
| QNX serial-driver integration | 20 % | Native io-char **BLOCKED** (investigation only, not counted). Implemented: pty bridge with termios → PL011 through the real devc-pty io-char tty; P1–P12, X1–X4. Not equivalent (IOCHAR §5) | 50 | 90 |
| Timing and performance | 15 % | Fixed-memory stats; 6 conditions with n/min/mean/p50/p95/p99/max; delivery separated from execution; tau re-evaluated. Missing: kernel latency (no decoder), soak | 85 | 95 |
| Concurrency, memory safety, source audit | 10 % | Happens-before arguments; stress tests; analyser 44/0; stack-protector build. Missing: TSan/ASan/UBSan, FORTIFY (toolchain) | 80 | 95 |
| Hardware regression and fault validation | 10 % | RC1 suite PASS; D14; X1–X8; storms under load. Missing: external wiring, reboot | 75 | 95 |
| Books and documentation | 5 % | K39–K45 with page-level traceability; all RC2 docs. Books only partly read (≈20 pages of B5) | 80 | 85 |
| **Weighted total** | 100 % | | **78.3** | **93.5** |

Calculation:
- Overall: 0.2·90 + 0.2·90 + 0.2·50 + 0.15·85 + 0.1·80 + 0.1·75 + 0.05·80 = 78.25 %.
- Feasible-only: 0.2·95 + 0.2·95 + 0.2·90 + 0.15·95 + 0.1·95 + 0.1·95 + 0.05·85 = 93.5 %.

The mission threshold (≥ 75 % of the feasible backlog) is met.

## 6. Final acceptance questions

1. **Does persistent ledger recovery work?** Yes, for `irqf-ledgerd` restarts, on the target:
   - L3: restore as an orphan with the owner pid.
   - L4: refusal of double admission.
   - L5: adoption.
   - L7/L7b: stale and exited owners released.
   - L9/L10/L12: corrupt, truncated and sequence recovery.
   - L13: a real driver client under restart.

   **Reboot persistence and a power cut during a save are not tested** (approval required). After a real reboot the record is ignored by design; this was only simulated with `-X` (L11).
2. **Does the supervisor detect guard failure?** Yes:
   - Exit/crash (S5: SIGKILL → RECOVERING).
   - Hang (S6: no heartbeat for 1007 ms → SIGKILL), with no false hang during back-off (S7).
   - Restart-limit give-up (S8).
3. **Can the supervisor safely restart the guard?** Yes:
   - It stops the orphaned driver first (SIGTERM, then SIGKILL after 2 s; SIGTERM always sufficed).
   - Restart after 199 ms, back-off 199/399/799 ms, GAVE_UP at the limit with the line released.
   - Traffic resumes afterwards (S10: 944 B identical).
4. **Does device evidence remain distinct from process evidence?** Yes:
   - Only the driver and guard write the record; the supervisor never does.
   - S9: the record cksum was identical before and after a guard failure, and the new driver started LATCHED.
   - S3: IDLE crashes are not evidence.
   - X8: guard killed mid-storm, record intact.
5. **Is the C11 telemetry implementation defensible under the memory model?** Yes:
   - Every shared word is `_Atomic` (no data race, so no UB). The release-fence/acquire-fence pairing makes an accepted snapshot untorn (CONCURRENCY §2).
   - Stress test: 518524 snapshots, 0 torn on 4 weakly ordered cores.
   - Residual: 32-bit sequence wrap (L-38).
   - No TSan (unsupported).
6. **Does the serial interface provide genuine QNX `io-char` integration?** **No, not as a native io-char driver.** What exists:
   - The fenced UART is reachable through a genuine io-char tty: the system's devc-pty, with termios carried to the PL011.
   - This is a bridge, with the differences listed in IOCHAR_INTEGRATION §5.
   - The RC1 `/dev/ser9` is a raw resource manager.
7. **If not, is the exact missing dependency documented?** Yes: the QNX character-I/O DDK, `libio-char` and `<sys/iochar.h>` (`TTYDEV`, `ttc`/`tti`/`tto`). They are absent from the image. io-char exists only statically linked inside `devc-serminiuart` and `devc-pty`. It is obtainable only with the QNX SDP on a build host (not installed). See IOCHAR_INTEGRATION §2 and §6.
8. **Is timer behaviour measured and correctly interpreted?** Yes:
   - Timers fire at the 1 ms tick: a 250 µs timer is ~750 µs late; TIMER_PRECISE gives no gain.
   - Containment (~6.33 ms) is understood as burst + 8 tick-bound holds, not service cost.
   - All figures are labelled user-space. **No kernel latency is claimed** (no trace decoder).
9. **Does containment remain effective under CPU load?** Yes:
   - 4 busy hogs on 4 cores: 5/5 storms contained in 6.343–6.363 ms (idle: 6.326–6.360 ms).
   - Service-pass p99 5.6 µs under load.
   - The same holds as uid 1000.
10. **Do all final binaries correspond to the audited source?** Yes:
    - The 9 deployed binaries are the build-29 output, compiled from the manifest in `native_build_29_deploy.txt`.
    - 50 of those 51 manifest files are byte-identical to the released source. The 51st, `tests/hw/rc2_timing.sh` (H2 fix), is a test script and not compiled into any binary.
    - The static analysis ran over the same source.
    - The binaries in the package are checked byte-for-byte against `/data/IRQ-Fence/bin` (§1, release verification).
11. **Are the regression results reproducible?** Yes, within the stated scope:
    - Every suite is a script in `tests/hw/` run from `~/irqf`.
    - Each suite ran at least twice across builds 26–29 with consistent results (e.g. containment 6.32–6.38 ms in every run; ledger, supervisor and pty suites identical in outcome). Earlier runs are kept.
    - The single non-reproduced event is the original D14 stall (L-42).
12. **Is the RC2 release package verified?** Yes, as recorded in `release/IRQ-Fence-RC2_VERIFICATION.txt`, which is kept outside the package because a package cannot contain its own verification. Six checks:
    1. The ZIP lists.
    2. It extracts.
    3. All source files are present.
    4. Every MANIFEST hash matches.
    5. The included binaries equal the deployed ones.
    6. The Windows and Pi copies are identical.
13. **Are all incomplete and hardware-dependent requirements explicitly documented?** Yes:
    - REQUIREMENTS_TRACEABILITY RC2 section: BLOCKED, PARTIALLY_IMPLEMENTED and NOT_IMPLEMENTED rows.
    - KNOWN_LIMITATIONS L-28…L-49.
    - Pending gates:
      - External UART wiring / pin mux.
      - Reboot and power-cut persistence.
      - HAM.
      - Native io-char.
      - QNX 8.0.5.
      - SDP cross-build.
      - Kernel-latency tracing.
      - Sanitizers.
