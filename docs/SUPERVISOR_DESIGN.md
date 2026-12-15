# irqf-supervisor: Design (RC2 Phase 2)

**Status:** REAL_HARDWARE_TESTED. Evidence: build 29, 10/10 required scenarios plus validation, `evidence/rc2/FINAL_supervisor_build29.txt`. The system startup scripts were **not** modified. The supervisor is started by hand or by the test scripts only.

Sources:
- `supervisor/irqf_sup.h`, `supervisor/irqf_sup_fsm.c`: pure policy state machine, unit-tested.
- `supervisor/irqf_supervisor.c`: the process.
- `guard/irqf_guard.c`: the `-S` status region and heartbeat.

## 1. Supervision hierarchy

```
 irqf-supervisor            (user process; NOTHING restarts it: no HAM on this image)
   │  posix_spawn, waitpid(WNOHANG) every 20 ms, guard heartbeat via shm /irqf.sup
   ▼
 irqf-guard  -S /irqf.sup   (publishes guard_pid, driver_pid, guard_hb every 20 ms)
   │  posix_spawn, waitpid, driver heartbeat + phase byte via shm /irqf.<name>
   ▼
 devc-irqf                  (handler thread; phase IDLE/SERVICE/RESET; heartbeat)
   │  InterruptAttachEvent(153, EXCLUSIVE), PL011 registers
   ▼
 PL011 UART2 hardware       (internal loopback in all tests)

 Persistent fault record: shm /irqf.<name> + disk mirror <file>.rec (CRC-16 x2),
 written ONLY by the driver (latch, strikes) and by the guard (device-evidence crashes).
 The supervisor never writes it.
```

### Status region `/irqf.sup` (`irqf_sup_region_t`, every field `_Atomic`)
- Identification: `magic`, `version`.
- Liveness: `guard_hb`, incremented by the guard every 20 ms, both while it supervises and while it sleeps in back-off.
- Pids: `guard_pid` and `driver_pid` (release store when spawned, 0 after reaping).
- State: `state`, `last_end`.
- Counters: `guard_starts`, `guard_failures`, `guard_hangs`, `orphan_stops`, `orphan_kills`.

`irqf-supervisor -q` prints all of it.

## 2. Who handles which failure

| Failed component | Detected by | Classified as | Action | Record |
|---|---|---|---|---|
| Driver exits 0 or 2 (stop, config) | guard | normal | guard exits 0 → supervisor STOPPED | unchanged |
| Driver dies in **SERVICE** or RESET (signal) | guard (phase byte) | **DEVICE evidence** | guard counts a crash; 3 → LATCHED; restart with back-off | guard writes crashes / latch |
| Driver dies in **IDLE** | guard | driver fault, **not** evidence | guard restarts the driver | unchanged |
| Driver hangs (no heartbeat 1 s in a running phase) | guard | DEVICE evidence if phase SERVICE | SIGABRT, then SIGKILL after 200 ms | as above |
| Guard exits 0 | supervisor | NORMAL | STOPPED, no restart | unchanged |
| Guard exits 3 (its own restart limit) | supervisor | GUARD_GAVE_UP | STOPPED, no restart: the guard's decision is respected (no restart loops stacked on restart loops) | unchanged |
| Guard exits 2 (config error) | supervisor | CONFIG | STOPPED (retrying cannot help) | unchanged |
| Guard exits 1, killed by a signal, or **hung** (no `guard_hb` change for `-w` ms → supervisor SIGKILLs it) | supervisor | **PROCESS evidence** (FAILURE / SIGNAL / HANG) | RECOVERING: stop the orphaned driver → BACKOFF → restart the guard, or GAVE_UP when the budget is exhausted | **untouched** |
| Supervisor dies | nobody | n/a | guard and driver keep running unsupervised; a new supervisor cannot adopt them (they are not its children) | unchanged |
| Hardware (PL011) misbehaves | driver (governor, self-test D14) | device | quarantine / latch; refuses to start if the loopback self-test fails | driver writes it |

Device evidence and process evidence stay separate by construction:
- Only the driver and the guard, which can see the driver's phase byte, write the latch record.
- A guard failure says nothing about the device, so the supervisor never touches the record.

S9 proves this: the record's `cksum` is identical before and after a guard failure, and the restarted driver still starts LATCHED.

### Why the orphaned driver must be stopped first
`devc-irqf` attaches vector 153 **EXCLUSIVE**. A guard that dies leaves its driver running and re-parented. A new guard's driver could not attach the line until that one is gone.

So RECOVERING sends SIGTERM to the orphan. That is the driver's orderly path: source off, record saved, line detached, exit 0. If it is still alive after 2 s, SIGKILL follows (with the L-25 caveat: after SIGKILL the UART source may stay enabled until the next start quiesces it). In every test the orderly SIGTERM sufficed: `orphan_kills=0`.

## 3. State machine (`irqf_sup_fsm.c`, pure functions, unit-tested)

```
                 spawn ok
   STARTING ───────────────► RUNNING
      ▲                         │ guard ended (waitpid)
      │                         ▼
      │          ┌──── classify(exit, code, signal, hang) ────┐
      │          │ NORMAL / GUARD_GAVE_UP / CONFIG             │ FAILURE / SIGNAL / HANG
      │          ▼                                             ▼
      │       STOPPED (final)                             RECOVERING
      │                                                  (stop orphaned driver:
      │                                                   SIGTERM, 2 s, SIGKILL)
      │                                                        │
      │                              failures > max_failures?  │
      │                     ┌──────────── yes ─────────────────┤ no
      │                     ▼                                  ▼
      │                 GAVE_UP (final, rc 4)              BACKOFF
      │                                               (200 ms, doubling, cap 5 s)
      └────────────── restart_due(now) ──────────────────────┘

   operator SIGTERM in RUNNING: SIGTERM to the guard (it stops the driver) → STOPPED
   operator SIGTERM in BACKOFF: STOPPED
```

### Bounded policy (no infinite loop)
- At most `max_failures` guard failures (default 5, `-r`) inside a window (default 60 s, `-W`).
- A guard that ran a full window before failing resets the failure count and the back-off. Test: `test_sup_policy` "long clean run resets the budget".
- The back-off doubles from 200 ms up to a 5 s cap.
- GAVE_UP is final: `restart_due` never fires again. Tested in the unit test and on hardware in S8 (`supervisor still running: no`, rc 4).
- Neither the supervisor nor the guard restarts the other in a loop: the guard never starts the supervisor, and the supervisor respects the guard's own give-up (exit 3).

### Failure-state sequences observed on the target (build 29)

```
S5  guard SIGKILLed:   RUNNING ─SIGKILL→ RECOVERING (SIGNAL; orphan 34070580 SIGTERM → gone)
                       → BACKOFF 199 ms → STARTING → RUNNING (new guard, new driver: traffic rx=944)
S6  guard SIGSTOPped:  RUNNING ─no guard_hb 1007 ms→ SIGKILL guard → RECOVERING (HANG) → orphan stopped
                       → BACKOFF 199 ms → RUNNING
S7  3 guard failures:  back-off 199 → 399 → 799 ms (doubling), 4 starts, 3 orphan stops
S8  -r 2, 3 failures:  failure 1 of 2 → 2 of 2 → GAVE_UP, rc 4, 0x99 owners 0, supervisor exited
```

## 4. Tests

### 4.1 Unit (`test_sup_policy`)
- Classification of all six end types.
- Failure vs non-failure.
- Back-off 200 → 400 ms.
- GAVE_UP after max+1 failures, and never restarted.
- Non-failure stops.
- Clean-window reset.
- Operator stop.

### 4.2 Target (`tests/hw/rc2_supervisor.sh`, build 29)

| # | Required test | Result |
|---|---|---|
| S0 | (extra) option validation, query without a region, strict guard `-r` | All rc 2 with a reason; query rc 1 |
| 1 | Driver exits normally | rc 0, STOPPED, guard_starts=1, failures=0 |
| 2 | Driver crashes during SERVICE (×3) | Guard: DEVICE EVIDENCE ×3 → LATCHED (reason 5). Supervisor: failures=0 (not its business). IMSC=0 afterwards |
| 3 | Driver crashes during IDLE | Guard: "driver fault", restarted, **no record** written. Supervisor untouched |
| 4 | Driver unresponsive (`-H 5` hang in SERVICE) | Guard: HANG 1008 ms → SIGABRT → evidence → LATCHED after 3. The guard kept beating; the supervisor stayed quiet |
| 5 | Guard terminates (SIGKILL) | RECOVERING → orphan stopped (gone) → restart in 199 ms |
| 6 | Guard heartbeat disappears (SIGSTOP) | "GUARD HANG: no heartbeat for 1007 ms; SIGKILL", guard_hangs=1, restarted |
| 7 | Repeated failures | Back-off 199/399/799 ms, guard_starts=4, failures=3 |
| 8 | Restart limit reached | GAVE_UP, rc 4, no loop, line released (0x99 owners 0) |
| 9 | Device latch preserved | Record cksum identical before and after the guard failure; restarted driver `state=LATCHED`, last_reason=5 |
| 10 | Healthy service resumes | S5: the new driver after recovery moved 944/944 bytes with 0 quarantines |
| X8 | (extra, Phase 7) guard killed **during a storm** | Orphan stopped, record intact, new driver starts LATCHED |

At the end: `0x99 owners 0` and `stray 0`, checked with root-visible `pidin` (H1).

## 5. What the supervisor cannot recover from (honest limits)
- **Its own death.** Nothing restarts `irqf-supervisor`: there is no HAM on the image (E7, BLOCKED) and the startup scripts were not modified. Its guard and driver keep running unsupervised.
- **Kernel or procnto failure, or a hard hang of the SoC.** No user process can recover from these. A hardware watchdog is not used (that would need board configuration changes).
- **A guard death at the exact instant its driver dies in SERVICE.** The guard cannot record that device evidence, and the supervisor deliberately does not guess.
- **SIGKILL of the orphan** (only after SIGTERM is ignored for 2 s) can leave the UART source enabled until the next start (L-25). It was not needed in any test.
- **pid reuse** between "guard reaped" and "orphan SIGTERM" is theoretically possible. The window is microseconds, and the pid comes from the region the dead guard wrote.
