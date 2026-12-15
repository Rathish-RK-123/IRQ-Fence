# Test Plan

> **Framework branch note (feature/qnx-native-independent):** this document describes RC2 (build 29) as released on `main`. On this branch the Raspberry Pi/PL011 files moved to `adapters/rpi4_pl011/` (`uart/` → adapter, `qnx/irqf_drv.c` → adapter, `tests/hw/` → `adapters/rpi4_pl011/tests/hw/`, `tools/irqf-demo.sh` → `adapters/rpi4_pl011/demo/`, `build/build_native.sh` → `adapters/rpi4_pl011/build/build_rpi4_legacy.sh`). Full path map: `docs/PLATFORM_INDEPENDENCE_AUDIT.md` section 4. Build-29 binaries are byte-reproducible only from `main`.

Each test carries exactly one class:
- HOST_TEST
- QNX_TARGET_SOFTWARE_TEST
- SYNTHETIC_FAULT_INJECTION
- REAL_UART_HARDWARE_TEST
- REAL_HARDWARE_INTERRUPT_TEST

Python model runs are HOST_TEST with the qualifier **(model)**. They verify the algorithm, never the C code.

| ID | Test | Class | Pass criterion | Gate | Runner |
|---|---|---|---|---|---|
| H1 | Bucket window bound, dense + random arrivals | HOST_TEST | worst grants in 10 ms ≤ B + D/τ + 1 = 45 | T1/E2 | model ✔, `test_core` |
| H2 | G2: no early token, backwards clock | HOST_TEST | no grant before epoch + τ | G2 | model ✔, C |
| H3 | Stuck source → QUARANTINED | HOST_TEST | ≤ 10 ms, reason DEFER_LIMIT, line masked, U1 = 0 | T2/E1 | model ✔, C |
| H4 | 5 strikes → LATCHED; backoff 100/200/400/800 ms; operator reset | HOST_TEST | exact sequence | T2 | model ✔, C |
| H5 | HAL error → Q → PROBING → ARMED; 60 s clean clears strikes | HOST_TEST | states and counters | — | model ✔, C |
| H6 | Failed probe = strike | HOST_TEST | strikes 2, reason PROBE_FAILED | — | model ✔, C |
| H7 | 16 unproductive passes → STUCK | HOST_TEST | reason STUCK | — | model ✔, C |
| H8 | Sentinel on quiet line | HOST_TEST | no quarantine; masks = unmasks = 100 | I5/U1 | model ✔, C |
| H9 | N1 deadline matching | HOST_TEST | stale counted, real pulse serves | N1 | model ✔, C |
| H10 | Legit 115200-baud traffic, 10 s | HOST_TEST | 0 holds, 0 quarantines | false-positive check | model ✔ |
| H11 | 1 ms 10 kHz burst | HOST_TEST | absorbed, no quarantine | — | model ✔ |
| H12 | Budget check 1.84 ms ≤ 2 ms | HOST_TEST | exact | start-up | model ✔, C |
| H13 | CRC-16 check value; two-copy record, torn write, corruption | HOST_TEST | 0x29B1; newest valid; corrupt ≠ blank | I1/E10 | model (CRC only) ✔, C |
| H14 | Seqlock read/write; reader refuses odd seq | HOST_TEST | — | — | C |
| H15 | Ledger: A never stretched; C then B stretched; refusal is atomic; release relaxes | HOST_TEST | — | T3/E8 | C |
| H16 | PL011 HAL on fake registers (ID, IDLE, HAL error, ICR clear, no-clear mode, source off) | HOST_TEST | — | — | C |
| Q1 | `qcc` build of all three binaries | (build gate) | exit 0, `-Werror` | Q1 | `build_qnx.ps1` |
| T1 | `irqf-test-core` on the Pi | QNX_TARGET_SOFTWARE_TEST | all pass | — | Pi |
| R1 | Attach + loopback setup, no traffic | REAL_HARDWARE_INTERRUPT_TEST | attach succeeds EXCLUSIVE; irqs = 0; state ARMED | G4 | Pi |
| R2 | Loopback traffic `-g 8` for 10 s | REAL_UART_HARDWARE_TEST | irqs > 0, rx ≈ tx, quarantines = 0, U1 = 0 | E2/E4-lite | Pi |
| H3b | Stuck source with a 1 ms timer tick (the S1 hardware condition) | HOST_TEST + on target | quarantined ≤ 10 ms, reason DEFER_LIMIT | E1 | model ✔, C ✔ |
| H17 | Mirror tri-state: absent / OK / bit-flip / truncated | QNX_TARGET_SOFTWARE_TEST | ABSENT / OK / CORRUPT / CORRUPT | E10/D5 | C ✔ |
| S1 | Synthetic stuck source `-x` | SYNTHETIC_FAULT_INJECTION | contained ≤ 10 ms after the first IRQ; strikes reach 5 → LATCHED; record mirrored | E1 | Pi (TEST build) ✔ |
| R3 | Loopback traffic `-g 32` for 10 s | REAL_UART_HARDWARE_TEST | as R2 (false-positive check at 4× the rate) | E2 | Pi ✔ |
| S2 | Restart after S1 | SYNTHETIC_FAULT_INJECTION | comes up LATCHED from the record; SIGHUP reset → PROBING | E10-lite | Pi |
| S3 | SIGSEGV in SERVICE (`-K n`, test build) vs external `kill -SEGV` while IDLE, under the guard | SYNTHETIC_FAULT_INJECTION | only SERVICE deaths counted; 3 → LATCHED; mirror updated | E6/I1 | Pi ✔ |
| S4 | Blank shm + junk or truncated mirror | SYNTHETIC_FAULT_INJECTION | starts LATCHED, reason 6; no record → ARMED | E10/D5 | Pi ✔ |

Not planned (blocked or out of scope today):
- E3 is partly done: `c` and re-delivery latency are measured (TEST_RESULTS §2); `c_o` is not separated.
- E5 (budget exhaustion), E7 (HAM), E9 and full E10 across a real reboot are still open. A reboot needs your approval.

## RC1 regression plan (`tests/hw/regression_rc1.sh`)

Run on the Pi as `qnxuser` from `~/irqf`: `sh tests/hw/regression_rc1.sh`. It uses only PL011 UART2 (vector 153) in internal loopback, its own `/irqf.r*` shm and `/data/IRQ-Fence/var/irqf_r*.rec`, and stops only processes it started (by pid).

| Test | Class | Pass criterion |
|---|---|---|
| T1 | QTS | 0 failed; 0 torn; 0 wrong |
| R1 | RHI | attach shows 0x99; 0 owners after stop |
| R2, R3 | RHI, RUA | 0 holds, 0 quarantines, u1_viol 0 |
| S1 | SFI | each episode contained (mask + source off) in < 10 ms; 5 strikes → LATCHED (3 trials) |
| S1L | SFI | Same under 4 busy loops (D13 regression) |
| S2 | SFI | LATCHED from mirror only; SIGHUP → PROBING → ARMED |
| S3 | SFI | 3 crashes → LATCHED reason 5; IMSC 0 |
| S4 | SFI | corrupt record → LATCHED reason 6 |
| H1 | SFI | hang detected ≈ w ms; 3 → LATCHED; IMSC 0 |
| H2 | SFI | IDLE stall → restart, no evidence, no record |
| I2 | RHI, QTS | admission visible; second refused; released on exit; ledgerd uid 1000 |
| U1 | RHI, RUA | identity 1000:1000; traffic OK; storm contained |
| C1 | RUA | read woken by write; bulk identical; SIGINT unblock 130 |
| V1 | QTS | every invalid option set refused with rc 2 |
| TM | QTS | report only (ClockPeriod read only) |