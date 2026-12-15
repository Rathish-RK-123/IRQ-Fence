# IRQ-Fence architecture overview (submission)

![IRQ-Fence architecture](ARCHITECTURE_DIAGRAM.svg)

For detail, see `ARCHITECTURE.md`, `SUPERVISOR_DESIGN.md`, `LEDGER_PERSISTENCE.md` and `IOCHAR_INTEGRATION.md`.

## Problem
A faulty device or a misconfigured interrupt source can raise interrupts faster than a driver can service them (an *interrupt storm*). On a real-time system the storm takes CPU time from higher-value work. If the fault persists, a restarted driver walks straight back into it.

## How IRQ-Fence contains it

1. **Rate bound.**
   - Every service pass of the interrupt handler needs a token from a token bucket (τ = 250 µs refill, burst 4).
   - With no token, the interrupt is *held*: the line stays masked (state DEFERRED) until a precise timer delivers a token.
   - CPU time spent on a storm therefore has a hard upper bound.
2. **Detection and quarantine.**
   - Repeated holds (the *defer limit*), a source that stays stuck, a HAL error or a failed probe count as a **strike**.
   - On a strike the driver masks the line, turns the UART interrupt sources off (QUARANTINED) and backs off 100 ms · 2^(s−1).
   - It then **probes** the device; a clean probe re-arms the line.
3. **Latching.**
   - At the fifth strike the line is **LATCHED**: masked, with its sources off.
   - A CRC-16 latch record is written twice in shared memory and mirrored to disk (tmp + fsync + rename).
   - A driver restarted with that record starts LATCHED. A corrupt record also yields LATCHED (fail-safe).
   - Only an **operator RESET** (SIGHUP) followed by a clean probe returns the line to ARMED.
4. **Process faults.**
   - `irqf-guard` spawns the driver and reads a phase byte in shared memory.
   - A crash while servicing the device is *device evidence*: three of them latch the line.
   - `irqf-supervisor` restarts a dead or hung guard and first stops the guard's orphaned driver.
5. **Observability.**
   - A 104-byte seqlock telemetry block publishes state, strikes, reason, irqs, passes, holds, quarantines, probes and invariant counters.
   - `irqf-tele` (demo addendum) reads it read-only.

## Design rule
**The policy is pure; the platform executes it.**
- `core/irqf_fsm.c` and `core/irqf_bucket.c` are portable C11 with no side effects. They take a timestamp and return action flags.
- The QNX layer (`qnx/irqf_drv.c`) executes those actions in a fixed order on one handler thread, which is the only code that touches UART registers.
- The same policy code is unit-tested on the target (395 tests in `irqf-test-core`).

## Platform facts (as tested)

| Item | Value |
|---|---|
| Board, OS | Raspberry Pi 4B (BCM2711), **QNX 8.0.0** (the kernel reports 8.0.0; 8.0.5 not installed, not claimed) |
| Compiler | QNX clang 22.1.8, native on the target, `-Wall -Wextra -Werror` |
| Interrupt line | PL011 UART2 at 0xfe201400, vector 153, `InterruptAttachEvent` EXCLUSIVE |
| UART testing | **Internal loopback only** (CR.LBE). No external wiring |
| Console | vector 0x7d, never touched |
| Client path | `/dev/ser9` raw resource manager, or a pty bridge (`-P`) via devc-pty. **The pty bridge is not a native io-char driver**: no io-char library or headers are on the image |
| Scheduling | handler thread SCHED_FIFO priority 20 (default); `-S` selects a sporadic server |
