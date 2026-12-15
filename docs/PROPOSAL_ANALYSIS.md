# IRQ-Fence — Proposal Analysis

Source: `docs/IRQ-Fence final architectural proposal for QNX OS 8.0.pdf` (23 pages, dated Dec 11, 2026, author "sam").
This file restates the proposal in its own terms. It adds nothing to the design. Where the proposal is silent or refers to material that is not in this repository, that is listed under "Missing information".

## 1. Problem (proposal §1)

On QNX OS 8.0 a device interrupt is serviced by a schedulable thread, not an ISR. The kernel masks the line and the line stays masked until the driver calls `InterruptUnmask()`. A faulty device cannot run kernel code, but it can still do two kinds of damage:

1. **Runaway source**: it re-asserts as fast as the driver unmasks, so the handler takes all the CPU its priority allows.
2. **Stuck source**: a cause bit never clears, so every pass does no useful work but still costs CPU.

The stock tools each cover part of this. `SCHED_SPORADIC` caps CPU but cannot tell busy from broken. HAM restarts a process, but on a broken device that brings the fault straight back. Masking stops the storm but also stops all service. APS is not available on QNX OS 8.0.

## 2. Thesis: four claims (T1–T4)

| # | Claim | Mechanism | Target gate |
|---|---|---|---|
| T1 | Passes in any window Δ ≤ B + ⌊Δ/τ⌋ + 2 | Token bucket on service passes. The line stays masked while the bucket is empty. Token guard G2 protects against early or rounded timers | E2 |
| T2 | A stuck or runaway source is held at zero CPU within ms, and sustained abuse ends in a latch | QUARANTINED (source off, line masked), backoff 100 ms→5 s, probe, 100 ms trial; 5 strikes → LATCHED | E1, E6 |
| T3 | Per-CPU interrupt load stays under the integrator's cap | `irqf-ledger` admission resource manager. It lengthens τ for class C, then B, never A | E8 |
| T4 | A crash or hang does not become a restart storm, and only device evidence latches | Phase byte in shared memory (I1), HAM heartbeat, `irqf-guard` respawn | E7 |

Explicit limits the proposal keeps to:
- The bound is a **policy bound on passes**, not a WCET proof.
- Containment is immediate, but **recovery takes hundreds of ms**.
- v1 covers **one exclusive line per driver**. Shared lines and MSI-X are out of scope.

## 3. Components

| Component | Kind | Role |
|---|---|---|
| `devc-irqf` | process; resmgrs `/dev/ser9` (libio-char) and `/dev/irqf/ser9` (iofunc) | UART driver with the governor; status and operator RESET |
| Handler thread | `SCHED_SPORADIC` 20/8, CPU 1, 2 ms per 10 ms, max_repl 1 | The only register owner (I3). Blocks only in `MsgReceivePulse()` |
| io-char thread (14), control (13), reporter (12) | threads in `devc-irqf` | TX kick via pulse; status/reset; HAM heartbeat + log + disk mirror |
| `irqf-ledger` (11) | process; `/dev/irqf/ledger` | Per-CPU admission; capacity released in `ocb_free` |
| `irqf-guard` | process | Spawns the driver, `waitpid()`, respawns. Started and restarted by HAM |
| HAM | system | Heartbeat watch, kills a hung driver, restarts the guard |
| `/irqf.ser9` (0600) | shm | Latch record (two CRC copies) + phase byte |
| `/irqf.ser9.tele` (0640) | shm | Seqlock telemetry (104 B), read-only for monitors |
| fs-qnx6 mirror | file | Latch carried across reboot (tmp + fsync + rename) |

Communication rule: only pulses (non-blocking) and client→server messages, so the send graph has no cycle.

## 4. State machine (§3)

States: ARMED, DEFERRED, QUARANTINED, PROBING, LATCHED, STOPPING.
- ARMED→DEFERRED: bucket empty (counted, not reported; G1).
- →QUARANTINED: `k_defer` consecutive holds, `stuck_limit` unproductive passes, or a HAL error (IIR 0xFF / reserved cause).
- QUARANTINED→PROBING: backoff ends (100 ms→5 s) and probe + reset succeed.
- PROBING→ARMED: 100 ms trial ends cleanly.
- →LATCHED: 5th strike, 3 device-evidence crashes, corrupt record, or a save/timer-setup fault.
- LATCHED→PROBING: operator RESET only, and only if probe + reset succeed.
- Clean timer: 60 s clean in ARMED clears strikes and crash counters.
- Timer pulses with a stale generation are counted and ignored (N1: deadline matching).

## 5. Invariants named in the proposal
- **I1** evidence-gated latch: only a death in phase SERVICE or RESET counts against the device.
- **I2** per-CPU admission by criticality (A/B/C).
- **I3** one register-owning thread; every IER write goes through `apply_ier()`.
- **I4** idle-aware liveness: heartbeat sent if blocked in receive or progress made.
- **I5** lost-edge sentinel (50 ms): mask, then a normal governed pass (N2).
- **U1** every unmask pairs with exactly one kernel mask (N4).
- **G2** never serve without a token; an early token timer re-arms itself.
- **G4** start-up order: attach `EXCLUSIVE | NO_UNMASK` → disable source → read record → mark run.

## 6. Quantitative targets (UART defaults)

τ = 0.25 ms, B = 4, c = 30 µs (assumed), c_o = 10 µs (assumed), T_s = 10 ms, C_s = 2 ms, 115 200 baud, RX trigger 8.
- N(10 ms) = 46 passes; I(10 ms) = 1.84 ms (18.4 %); steady-state u = 16 % ≤ ledger cap 20 %.
- Start-up check: (B + ⌊T_s/τ⌋ + 2)(c + c_o) ≤ C_s → 1.84 ms ≤ 2 ms.
- Worst hold of a pending byte ≤ τ + 20 µs = 0.27 ms.
- Quarantine of a stuck source 2.02 ms after onset (host model); E1 requires ≤ 10 ms on target.
- Crash recovery < 0.5 s (E6); hang ≈ 250 ms (50 ms × 5) + respawn (E7).
- c and c_o are **assumptions** until E3 measures them.

## 7. Security (§5)
Run as uid/gid `irqf`. Keep and lock `PROCMGR_AID_INTERRUPT`, `IO`, `HIGH_RESOLUTION_TIMER`. Deny and lock PATHSPACE (after attach), MEM_PHYS ("only an MMIO HAL needs it"), SPAWN, FORK, SETUID, SETGID, PRIORITY. Use a `_NTO_CHF_PRIVATE` channel and length-check devctls. Optional secpol type `devc_irqf_t`.

## 8. Validation gates (all open per the proposal)
Q1 (qcc build), E1 (start-up + stuck-source quarantine, using the QEMU `edu` device), E2 (hold/overrun loopback), E3 (measure c, c_o, B_i, IST latency), E4 (io-char 1 MB both ways), E5 (sporadic + priority-15 deadline), E6 (crash), E7 (hang), E8 (ledger), E9 (IST affinity), E10 (latch across reboot), E11 (least privilege). Suggested order: Q1, E1, E3, E2, E6, E7.

## 9. Platform the proposal was written for
The proposal is written for **x86_64**: a **16550 UART** using **port I/O** (`PROCMGR_AID_IO`, IIR/IER/LSR registers), **IRQ 4**, the **QEMU `edu`** device as the stuck-source generator, and `build/Makefile.qnx` building for x86_64. It does not mention the Raspberry Pi 4, BCM2711, PL011, the mini-UART or the GIC. See `TECHNICAL_FEASIBILITY.md`.

## 10. Missing information (not invented here)
1. **`irqfence-final.zip` is not in the repository.** §7 says the complete source, including the host-tested C11 core, is in it. Nothing in `docs/` contains code. Until the zip is supplied, every "Host-tested" status and the verbatim host output in §7 count as **prior claims, not reproducible evidence**.
2. The v1.0 and v2 audit documents (C-01..C-10, H-01..H-22, C1..C17) are referenced but not supplied.
3. The `edu` stuck-source test driver ("unchanged and not reissued") is not supplied, and it is QEMU-only anyway.
4. Values not given: `stuck_limit`, the exact backoff growth law between 100 ms and 5 s, the ledger devctl protocol, the telemetry struct layout (only "104 bytes" is given), the latch record layout, and the `opts.c` option names apart from `-X` and `-c k:U_k`.
5. Which UART and IRQ "ser9" maps to on any real board.
6. Whether HAM (`ham`) is present in the target image.
