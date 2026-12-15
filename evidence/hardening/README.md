# Evidence: hardening pass (2026-12-15)

All the outputs below come from a Raspberry Pi 4B running QNX 8.0.0 (AArch64) with native QNX clang 22.1.8, except the security scans, which ran on the development host with git. The files are unedited apart from the target's network address, which never appears in them.

| File | What |
|---|---|
| `validation/report.tsv`, `validation/report.json` | final master validation (`tests/run_all_validation.sh` with `IRQF_HW=1 IRQF_BENCH=1 IRQF_SOAK_MIN=5`): one PASS/FAIL/BLOCKED/NOT_TESTED line per item |
| `validation/console.txt` | console output of that run |
| `validation/logs/<ID>.log` | full output of every item. B1–B6: builds and cross-compile; T1–T6: suites; P1: bench; S1: 5-minute soak; H1–H3: PL011 hardware and kernel-trace latency |
| `validation_run1_T3/` | the **first** final run, kept as evidence. T3 (`irqf-test-rdi`) failed 3 of 203 checks. The cause was a test defect: those checks polled for the transient QUARANTINED state, which can last less than one poll when the backoff is shorter than the durable record write (L-68). The checks now wait for the quarantine counter instead. After the fix: 5 consecutive runs at 203/203, then the final run |
| `rdi.txt` | standalone `irqf-test-rdi` T01–T26 with the final test code (first of 5 consecutive 203/203 runs) |
| `persistence.txt` | `tests/qnx/test_persistence.sh` P01–P13, 52/52 |
| `lifecycle.txt` | `tests/qnx/test_lifecycle.sh` L0–L10, 32/32 |
| `bench.txt` | `tests/qnx/bench_run.sh`: the run whose figures are quoted in `PERFORMANCE_METHODOLOGY.md` §3–4 |
| `latency_trace.txt` | `latency_trace_pl011.sh`: the run quoted in §2 (n = 300 of 300 matched). The final master run (H3) repeated it: n = 300 of 300 matched, p50 63.4 µs, p99 144.7 µs, max 160.9 µs (the first final run, `validation_run1_T3/`: 276 deliveries inside its trace window, all matched) |
| `cross_compile.txt` | `tests/check_cross_compile.sh`: x86_64 25/25 with the same ABI layout; i386 unsupported by the QNX 8.0 headers; ARMv7 blocked |
| `soak30.txt` | 30-minute soak: 8 drivers, 187 storms, 62 driver crashes, 18 `irqf-svcd` SIGKILLs. PASS, no leak |
| `security_scan_tree.txt`, `security_scan_history.txt` | `tools/security_scan.sh` on the final tree (no HIGH finding) and over the git history (private-IPv4 class only; L-72). Matched values are never printed |

**Final master result:** 20 PASS, 0 FAIL, 7 BLOCKED, 2 NOT_TESTED, exit 0 (`validation/console.txt`).

**Observation during the final run.** While the bench (P1) and the 5-minute soak (S1) were saturating the target, SSH connections to it timed out (no banner) for a few minutes. The target recovered by itself, and every item passed. Synthetic overload of this kind starves normal-priority processes such as `sshd`. This was observed, not measured.

Interpretation and figures: `docs/PERFORMANCE_METHODOLOGY.md`, `docs/HARDENING_CHECKLIST.md`, `docs/SECURITY_AUDIT.md`, `docs/VALIDATION_MATRIX.md` §5.
