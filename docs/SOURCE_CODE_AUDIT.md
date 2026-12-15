# Source-code audit (RC1, independent review): defects and verification

Every file under core/, uart/, qnx/, ledger/, guard/, telemetry/, tests/, tools/ and build/ was read in full.

All fixes were built natively on the target (QNX 8.0.0, QNX clang 22.1.8, `-Werror`) as build 25 and verified on the deployed binaries:
- full raw output: `evidence/rc1/FINAL_regression_rc1_build25.txt`
- the target suite passed **270/270**.

No sanitizer is available: the target's clang rejects `-fsanitize=thread|address|undefined` (`evidence/rc1/headers_rc1_apis.txt`), and the Windows host has no compiler. Concurrency is instead verified by stress tests on the 4-core target:
- seqlock stress: about 600k snapshots, 0 torn;
- SPSC ring stress: 8 MiB, 0 wrong bytes.

| ID | Severity | File / function | Root cause | Fix | Regression test | Status |
|---|---|---|---|---|---|---|
| D13 | **High** | `qnx/irqf_drv.c` main (scheduling) | SCHED_SPORADIC low priority 8 sits below normal priority 10. Under CPU load the storm was **never contained**: 0 quarantines in 3 s, timer pulses 10.75 ms late | SCHED_FIFO by default; sporadic is opt-in (`-S n`, n ≥ 11 and < prio) | S1L (3 loaded trials: contained in 6.43 ms) | Fixed, REAL_HARDWARE_INTERRUPT_VERIFIED |
| A1 | High (formal UB) | `telemetry/irqf_tele.c` | Seqlock payload copied with `memcpy` while concurrently written (C11 data race) | 12 `_Atomic uint64_t` words, relaxed accesses, Boehm fences; lock-free asserted | `test_tele_concurrent` | Fixed (build 19+) |
| A4 | Medium | `irqf_tele_init` | `atomic_init` (non-atomic) on shm possibly already being read; seq reset to 0 | Initialisation is itself a seqlock write; seq keeps increasing | `test_tele_reinit` | Fixed |
| A2 | Medium | `irqf_record.h` phase | `volatile` gives no inter-process ordering | `_Atomic uint8_t`, release/acquire | S3 | Fixed |
| A3 | Low | CRC | Lazy table initialised without synchronisation | Bitwise CRC | `test_record` | Fixed |
| R3 | Low | `irqf_rec_t` | Implicit trailing padding: unspecified bytes written to mirror files | Explicit zeroed `pad2`; size/offset static asserts | `test_record_layout` | Fixed |
| L-a | **High** | `ledger/irqf_ledger.c` util_ppm/tau_for | `cost*1e6` overflows uint64 above ~1.8e13 ns and wraps to a small value, so the request could be over-admitted | Values > 10 s count as a full CPU; the protocol refuses them | `test_ledger_overflow_and_ids` | Fixed |
| L-g | Low | ledger id allocation | `next_id` wrap could issue id 0 (which means "refused") or an id still in use | `alloc_id` skips 0 and ids in use | same | Fixed |
| D-A | Medium (UB) | drv `parse` | `-C 40` → `1u << 40` (shift past width); unchecked `atoi`/`strtoull` | Strict range-checked parsing of every numeric option | V1 (all refused, rc 2) | Fixed |
| D-B | Medium | drv `-l` | Admission was made on cpu 0 when `-C` was absent | `-l` requires `-C` | V1 | Fixed |
| D-N | Low | drv `-t` | tau × 1000 could overflow | tau limited to 1..1,000,000 µs | V1 | Fixed |
| L3 | High | drv crash | A crash left the UART source enabled (IMSC 0x450) | Fatal-signal handler stores IMSC = 0 | S3, H1 (IMSC 0) | Fixed |
| L1 | Medium | drv error paths | Line not released explicitly after attach | `pl011_source_off` + `InterruptDetach` | code review | Fixed |
| P2 | Low | `pl011_service` | RX bytes past the 256-byte queue silently lost, no consumer | Optional SPSC ring plus `rx_drops` counter | `test_pl011_datapath` | Fixed |
| R4/R10 | Low | guard | Magic numbers 3/5 duplicated FSM constants; restart limit exhausted silently with rc 0 | Uses `irqf_cfg_defaults`/`IRQF_R_CRASHES`; prints and exits 3 | S3, H1 | Fixed |
| B1 | Low | `build/Makefile.host` | Stale source list, so it could not link | Updated | not runnable (no host compiler) | Fixed, untested |
| P1 | Nit | `pl011.h` | I3 "only IMSC writer" contradicted by the crash quiesce | Exception documented | — | Fixed |

## Patch-history items re-verified in the final source

- `pl011_probe` reads only FR/IFLS/IMSC inside the 0x200 block; there is no +0xFE0 access anywhere (`tools/pl011_peek.c` also refuses offsets > 0x1FC).
- IFLS is checked as a 12-bit field (BCM reset value 0x492).
- The containment timestamp is taken when SOURCE_OFF executes. Persistence (fsync, 28–52 ms) is reported separately.
- The build script now always prints full logs and checks exit codes; the deploy script keeps the previous binaries in `bin_prev/`.

## New in RC1 (implemented and tested on the target)

- `/dev/ser9` raw-byte resource manager (`qnx/irqf_dev.c`). This is **not io-char**: the image has no io-char library, and `stty` reports "Not a terminal device".
- Guard heartbeat hang detection (`-w`).
- `-u` privilege drop for the driver and `irqf-ledgerd`.
- `-T` tick-only timers.
- `tools/irqf_timing.c`.
- `tests/hw/regression_rc1.sh`.

## Open nits (documented, not fixed in RC1)

| ID | Severity | Location | Note |
|---|---|---|---|
| N1 | Nit | `irqf_ledgerd.c` main | `-c/-n/-m` use `strtoul` without an end check. Garbage parses as 0: cap and ncpu are then refused, and a mode of 0 fails closed. Not exploitable; it should use the driver's strict parser |
| N2 | Nit | `irqf_ledgerd.c` read | The status text is rendered per read, so a reader that splits a read can see two different snapshots |
| N3 | Nit | ledger cap = 1,000,000 ppm | Allowed; it admits 100 % of a CPU to interrupt work. The operator's choice |
| N4 | Nit | `irqf_tele.c` version field | Written once at init, outside the seqlock (readers check `seq` first) |
| L-25 | Medium | guard SIGKILL path | Not fixable in-process. See KNOWN_LIMITATIONS |
| L-26 | Medium | ledger persistence | See KNOWN_LIMITATIONS |
