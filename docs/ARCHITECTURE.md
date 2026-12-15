# Architecture

> **Framework branch note (feature/qnx-native-independent):** this document describes RC2 (build 29) as released on `main`. On this branch the Raspberry Pi/PL011 files moved to `adapters/rpi4_pl011/` (`uart/` → adapter, `qnx/irqf_drv.c` → adapter, `tests/hw/` → `adapters/rpi4_pl011/tests/hw/`, `tools/irqf-demo.sh` → `adapters/rpi4_pl011/demo/`, `build/build_native.sh` → `adapters/rpi4_pl011/build/build_rpi4_legacy.sh`). Full path map: `docs/PLATFORM_INDEPENDENCE_AUDIT.md` section 4. Build-29 binaries are byte-reproducible only from `main`.

## 1. Layers

```
                 +---------------------------------------------------+
  QNX process    |  devc-irqf  (qnx/irqf_drv.c)                       |
  (AArch64)      |   main thread = handler thread (register owner, I3)|
                 |   MsgReceivePulse <- IRQ | TIMER | SENTINEL | STOP |
                 |        |                                    ^      |
                 |        v  events                    actions |      |
                 |   +-----------------------------------------+--+   |
   portable C11  |   | core/irqf_fsm.c   (policy, side-effect free)|  |
                 |   | core/irqf_bucket.c (token bucket, T1/G2)    |  |
                 |   +--------------------------------------------+   |
                 |   uart/pl011.c  (HAL, MMIO via volatile ptr)       |
                 |   telemetry/irqf_record.c  (2-copy CRC record, I1) |
                 |   telemetry/irqf_tele.c    (seqlock 104 B)         |
                 |   telemetry/irqf_mirror.c  (tmp+fsync+rename)      |
                 +---------------------------------------------------+
   irqf-guard (guard/irqf_guard.c): posix_spawn + waitpid, reads phase byte
   ledger/irqf_ledger.c: admission arithmetic (resource manager NOT built)
   shm: /irqf.ser9 (phase + record, 0600)   /irqf.ser9.tele (0640)
   disk: /data/IRQ-Fence/var/irqf.rec (mirror; designed to survive a reboot, not tested by a controlled reboot)
```

The key design choice is that **policy is pure and the platform only executes actions** (DD-03).
- `irqf_fsm_*()` take `now_ns` and return a set of action flags.
- The QNX layer executes them in a fixed order: MASK, SOURCE_OFF, PROBE, SERVICE, SOURCE_ON, UNMASK, ARM/DISARM, SAVE, DETACH.
- SERVICE and PROBE results are fed back as new events.

The same policy therefore runs unchanged in host tests, in the Python model and on QNX.

## 2. State machine

```
            irq & token            bucket empty (hold)
   ARMED --------------> SERVICE   ARMED/PROBING ------> DEFERRED --timer & token--> (resume)
     ^                                   |                  |
     | probe trial ends (100 ms)         | k_defer holds / stuck_limit idle / HAL error / probe fail
  PROBING <-- probe+reset ok -- QUARANTINED <---------------+   (strike++, source off, line masked,
     ^                              |  backoff 100 ms * 2^(s-1), max 5 s)
     |                              | strike == 5
     +---- operator RESET + probe ok --- LATCHED (masked, record saved; survives restart; reboot: by design, untested)
   any --stop--> STOPPING (source off, detach)
```

## 3. Invariants and where they are enforced

| Inv. | Enforcement |
|---|---|
| T1 / G2 | `irqf_bucket_take()` is the only way to get SERVICE; early timers re-arm (`early_timers`) |
| G1 | Holds are counted (`holds`), not logged |
| U1 | `kmask` counter: +1 per IRQ event or sentinel MASK, −1 per UNMASK; violations counted |
| N1 | Timer pulses are validated against the armed deadline; others are counted as `stale_timers` |
| I1 | Phase byte set to SERVICE/RESET around HAL calls; the guard counts only those deaths |
| I3 | One thread; `pl011_apply_imsc()` is the only IMSC writer |
| I4 | **Not implemented** (needs HAM) |
| I5 | A 50 ms periodic timer issues the sentinel: MASK, then a governed pass. An idle sentinel pass is not unproductive evidence |
| G4 | Source off → attach (EXCLUSIVE, NO_UNMASK or immediate mask) → read record → program UART → `irqf_fsm_start` |

## 4. Threads and priorities (QNX)

| Thread | Policy | Notes |
|---|---|---|
| handler (main) | SCHED_SPORADIC prio 20 / low 8, 2 ms per 10 ms, max_repl 1; falls back to FIFO | `-C` sets the runmask |
| signal thread | inherits | `sigwait` → `MsgSendPulse` (STOP, or RESET on SIGHUP) |

The proposal's separate io-char, control and reporter threads, and the `irqf-ledger` resource manager, are not implemented (KNOWN_LIMITATIONS).

## RC1 component view (build 25)

| # | Component | Source | Status |
|---|---|---|---|
| 1 | Token bucket | `core/irqf_bucket.c` | QNX_TESTED |
| 2 | Governance FSM | `core/irqf_fsm.c` | QNX_TESTED, REAL_HARDWARE_INTERRUPT_VERIFIED |
| 3 | Persistent latch record (CRC-16, two copies) | `telemetry/irqf_record.c` | QNX_TESTED |
| 4 | File mirror | `telemetry/irqf_mirror.c` | QNX_TESTED |
| 5 | Telemetry seqlock (C11 atomics) | `telemetry/irqf_tele.c` | QNX_TESTED (stress) |
| 6 | PL011 access (bounded service, quiesce) | `uart/pl011.c` | REAL_UART_VERIFIED (loopback) |
| 7 | SPSC rings | `uart/irqf_ring.c` | QNX_TESTED (stress) |
| 8 | Driver main: IST, timers, pulses, sentinel | `qnx/irqf_drv.c` | REAL_HARDWARE_INTERRUPT_VERIFIED |
| 9 | Client data path `/dev/ser9` | `qnx/irqf_dev.c` | REAL_UART_VERIFIED (loopback; not io-char) |
| 10 | Crash quiesce handler | `qnx/irqf_drv.c` | QNX_TESTED (S3, H1) |
| 11 | Least privilege (`-u`) | `qnx/irqf_drv.c`, `qnx/irqf_ledgerd.c` | QNX_TESTED |
| 12 | Interrupt-budget ledger core | `ledger/irqf_ledger.c`, `irqf_ledger_proto.c` | QNX_TESTED |
| 13 | Ledger resource manager | `qnx/irqf_ledgerd.c` | QNX_TESTED |
| 14 | Supervisor with heartbeat | `guard/irqf_guard.c` | QNX_TESTED |
| 15 | HAM integration | — | BLOCKED (no HAM on the image) |
| 16 | Timing tool and register peek | `tools/irqf_timing.c`, `tools/pl011_peek.c` | EXECUTED_ON_QNX |

Threads in `devc-irqf`: the main IST thread (FIFO 20 by default; it receives IRQ, timer, sentinel, TX and signal pulses) and, with `-s`, one I/O thread (FIFO prio−10). They share only C11 atomics and the SPSC rings. The IST never blocks on a client.
## RC2 component view (build 29)

```
 irqf-supervisor ──/irqf.sup (guard_hb, pids, counters)──┐
   │ posix_spawn / waitpid / SIGKILL on hang              │
 irqf-guard -S ──/irqf.<name> (phase, heartbeat, record)──┤ device evidence: guard + driver only
   │ posix_spawn / waitpid / SIGABRT→SIGKILL              │
 devc-irqf ─ handler thread (FIFO 20): governor FSM + PL011 (sole register owner)
   ├─ -s : I/O thread  → /dev/ser9 raw resmgr        ┐ SPSC rings (one producer
   └─ -P : pty-in / pty-out threads → devc-pty tty   ┘  and one consumer each)
          termios → cfg_req atomic word + CODE_CFG pulse → handler applies the format
 irqf-ledgerd ── /dev/irqf/ledger ── state dir: ledger.A / ledger.B (CRC-32, seq, boot id)
```

Details:
- SUPERVISOR_DESIGN.md: failure states.
- LEDGER_PERSISTENCE.md: restore policy.
- IOCHAR_INTEGRATION.md: what is and is not io-char.
- CONCURRENCY_AND_MEMORY_SAFETY.md: shared-state inventory.
