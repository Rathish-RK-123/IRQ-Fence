# Design Decisions

| ID | Decision | Reason | Alternatives rejected |
|---|---|---|---|
| DD-01 | Use the **PL011** UART HAL in place of the proposal's 16550/port-I/O HAL | The Pi 4 has no 16550 or port I/O. The PL011 is documented (ARM DDI 0183) and its internal loopback (`UARTCR.LBE`) creates real interrupts without wiring | Mini-UART (AUX), which is often the console and shares the AUX line with SPI |
| DD-02 | MMIO via `mmap_device_memory` | Needs `PROCMGR_AID_MEM_PHYS`. The proposal denied it ("only an MMIO HAL needs it"), and this is that case | — |
| DD-03 | Pure policy core returning action flags | Host-testable without hardware, keeps platform code thin, and lets the identical algorithm run in the model | Policy interleaved with QNX calls (untestable here) |
| DD-04 | `k_defer = 8`, `stuck_limit = 16` (**the hold rule is revised by DD-04r**) | The proposal does not give values. Originally 8 *consecutive* holds at τ = 250 µs ≈ 2 ms of sustained > 4 kHz (model: quarantine at 1.81 ms, matching the proposal's 2.02 ms). On the target this never fired; see DD-04r. 16 idle passes tolerates a few spurious IRQs | Values that quarantine within one τ (false positives on bursts) |
| DD-05 | Backoff doubles from 100 ms, capped at 5 s (100/200/400/800, then strike 5 latches) | The proposal gives only the 100 ms→5 s range | Linear growth |
| DD-06 | N1 is implemented as **deadline matching** (a pulse is valid only if now ≥ the armed deadline), with no generation numbers | A QNX timer's `sigevent` is fixed at `timer_create`, so a pulse cannot carry a per-arming generation without re-creating the timer | Re-creating the timer for each arming |
| DD-07 | Latch record = phase byte + two CRC-16 copies with sequence numbers. Both copies invalid but not blank → treat as **corrupt → LATCHED** | The proposal requires "corrupt record → LATCHED" but gives no layout | Single copy (a torn write loses the latch) |
| DD-08 | The I5 sentinel runs only when ARMED, idle and unmasked. An idle sentinel pass does not count toward `stuck_limit` | Otherwise a quiet line would be quarantined after 16 × 50 ms | Counting them (the model showed the false quarantine risk) |
| DD-09 | Baud divisor 26/3 assumes a 48 MHz UARTCLK | Common Pi 4 firmware value, **still unverified** (L-20). Irrelevant in internal loopback, where both ends share the clock | — |
| DD-10 | The driver accepts only the five BCM2711 PL011 bases and refuses UART0 without `-U` | Prevents mapping arbitrary physical memory, and protects the console/Bluetooth UART | Free-form base address |
| DD-11 | The build fails if `_NTO_INTR_FLAGS_EXCLUSIVE` is missing (unless overridden) | Masking a shared line during quarantine would starve the other driver on it (directive §2) | Silently attaching shared |
| DD-12 | The synthetic stuck source (`-x`) is compiled only with `-DIRQF_TEST` and allowed only with `-L` | Fault injection must be labelled and impossible on real pins | Always-available flag |
| DD-13 | Ledger: integer ppm with round-up, all-or-nothing admission on a scratch copy | Admission must never under-estimate load, and a refused request must change nothing | Floating point |
| DD-14 | Python reference model kept as an independent check | **Superseded in part:** the C suite now runs on the target (125/125). The model is kept, labelled as a model, and updated with every policy change (DD-04r) | Claiming model results as C results |

## Decisions made from on-target evidence (this session)

| ID | Decision | Reason (evidence) | Alternatives rejected |
|---|---|---|---|
| DD-04r | **Revises DD-04.** `k_defer = 8` holds **within a 20 ms window** (`hold_window_ns`), no longer 8 *consecutive* holds | S1 run 1 (`evidence/hw/S1_synthetic_stuck_source.txt`): with the 1 ms system tick the token timer fires ~0.7 ms late, the bucket regains ~3 tokens, and token passes interleave every hold. The consecutive rule never fired in 6 s (5999 holds, 0 quarantines). Window = 20 ms: E1 needs ≤ 10 ms, and in the 1 ms-tick case 8 holds take ~7 ms | (a) Reset only on a full bucket: same flaw. (b) Treating re-assertion as unproductive: misclassifies real high-rate RX. (c) Lowering the system tick: a system-wide change, not ours to make (L-15) |
| DD-15 | No PrimeCell-ID probe. Plausibility probe of in-block registers only (FR, IFLS, IMSC reserved bits; reject 0xFFFFFFFF). Map one page-aligned page | `evidence/pi/pl011_peek_1.txt`: reading +0xFE0 faults. BCM2711 PL011 blocks are only 0x200 apart, so the TRM's ID registers do not exist there | Trusting the ARM TRM layout |
| DD-16 | IFLS: preserve bits 6–11 and write only the 6-bit trigger field. The probe masks IFLS with 0xFFF | BCM2711 IFLS resets to 0x492 (`pl011_peek_2.txt`). R1 attempt 1 refused the UART | Writing all 32 bits |
| DD-17 | Stuck-source kick writes 24 bytes (> 16-entry trigger) | The PL011 TX interrupt fires when the FIFO level passes *down* through the trigger; 8 bytes never crossed it | — |
| DD-18 | `TIMER_PRECISE` is requested, with a fallback to plain absolute timers if refused | Present in the QNX 8.0 `<time.h>` (`evidence/pi/headers_timer_precise.txt`). The measured effect is nil on this image (L-15), but it is harmless and correct if the kernel honours it | Raising `ClockPeriod` system-wide |
| DD-19 | Corrupt record in **either** store → LATCHED. `irqf_mirror_read` is tri-state; only ENOENT means "absent" | Review found D5: after a reboot (blank shm), a corrupt mirror started the line ARMED: fail-open. Verified fixed by S4 | Treating every unreadable mirror as absent |
| DD-20 | Containment is measured at SOURCE_OFF/MASK on entry to QUARANTINED/LATCHED, separate from persistence | The action loop executes MASK, then SOURCE_OFF, …, then LATCH_SAVE. Persistence (fsync, 24–35 ms) must not be reported as reaction time (D7) | One combined "time to quarantine" |
| DD-21 | `irqf-guard -m <mirror>` writes crash counts to the mirror | L-09: otherwise a reboot forgets a crash-latch. Verified by S3 | Leaving persistence to the driver only |
| DD-22 | Native on-target build (QNX clang 22.1.8 shipped on the image) instead of a `qcc` cross-build | No SDP on the host. The target toolchain is an installed component (tier 2), not an unverified download. Nothing was installed or changed on the OS | Installing an unverified cross-toolchain |

## Decisions made after the power-loss recovery (C11 / lifecycle audit, E8)

| ID | Decision | Reason (evidence) | Alternatives rejected |
|---|---|---|---|
| DD-23 | Seqlock payload is 12 `_Atomic uint64_t` words with relaxed access. The writer does: seq odd (relaxed), release fence, data, seq even (release). The reader does: seq (acquire), data, acquire fence, seq. Lock-freedom is asserted at compile time | Removes the C11 data race (D8, old L-10). Byte layout unchanged (104 B), so `od` readers still work. Stress test on 4 cores: 0 torn | Mutex (would block the handler thread); keeping `memcpy` ("benign in practice") |
| DD-24 | `irqf_region_t.phase` is `_Atomic uint8_t` (release / acquire) | `volatile` gives no inter-process ordering (D9) | — |
| DD-25 | Bitwise CRC-16/CCITT-FALSE, no table | Removes the unsynchronised lazy table initialisation (D10); 24-byte records make speed irrelevant | Building the table at start-up (works, but adds an ordering rule) |
| DD-26 | Fatal-signal handler (SEGV, BUS, ILL, FPE, ABRT) does one store IMSC = 0, then dies by the same signal (`SA_RESETHAND`). The pointer is cleared before `munmap` | Measured: a crash left IMSC 0x450 (D11). One MMIO store is async-signal-safe in practice. Re-raising keeps the guard's signal and phase evidence intact | Doing nothing (relies on undocumented kernel detach behaviour); a full clean-up in the handler (not async-signal-safe) |
| DD-27 | Ledger resource manager: single dispatch thread; text protocol; admissions owned by the open descriptor and released in `close_ocb` | Single thread makes I2 all-or-nothing with no locks. Descriptor ownership means a dead client cannot leak budget (verified with SIGKILL). Every API was checked against the installed 8.0 headers | `devctl` binary protocol (needs a shared header for every client); multi-threaded pool (needs locking) |
| DD-28 | The driver admits itself (`-l`) **before** attaching and keeps the descriptor for its lifetime | Load must be admitted before the line can generate it. Death releases the budget automatically | Admitting after attach (load could exceed the cap in between) |
## RC1 decisions (2026-12-15)

| ID | Decision | Rationale | Alternatives rejected |
|---|---|---|---|
| DD-29 | **SCHED_FIFO is the default.** SCHED_SPORADIC is opt-in (`-S low`, 11 ≤ low < prio) | D13: with sporadic low priority 8, ordinary load at 10 starved the IST and storms were never contained. The token bucket already bounds the driver's CPU use, so a sporadic budget adds no safety and created a failure mode | Keeping sporadic with a higher low priority by default (silently wrong on any system with higher load priorities) |
| DD-30 | Client data path `/dev/ser9` as a raw iofunc resource manager over SPSC rings, served by a separate I/O thread at prio−10; reply-later for blocking reads | io-char is absent from the image. The IST must never block on a client, so the rings decouple them. A pulse (not a lock) hands off TX | Building on io-char (unavailable); serving clients from the IST thread (unbounded blocking) |
| DD-31 | Least privilege: lock only IO, INTERRUPT and HIGH_RESOLUTION_TIMER (`PROCMGR_AOP_ALLOW|LOCK`, non-root), then setgid/setuid to `-u uid:gid`. A failed drop is fatal | Root is needed only for mapping and attach. After that the driver runs as uid 1000 (verified with `pidin`) | Staying root (L-24); secpol (absent on the image) |
| DD-32 | Heartbeat: one `_Atomic uint64_t` incremented once per main-loop pulse; guard `-w` hang timeout; SIGABRT, then SIGKILL after 200 ms | One service point proves the whole loop progresses (BOOK_KNOWLEDGE K35). SIGABRT lets the quiesce handler run first | A timer-driven heartbeat (would survive a hung loop) |
| DD-33 | Strict numeric option parsing with explicit ranges; exit 2 on any invalid value | Removes UB (`1u<<40`) and overflow (audit D-A, D-N) | `atoi` |
## RC2 decisions (2026-12-15)

| ID | Decision | Reason | Rejected alternative |
|---|---|---|---|
| DD-34 | Ledger persisted as a fixed 1620 B little-endian record with CRC-32, written to A/B slots by `.tmp` + fsync + rename + dir fsync | A crash at any point leaves a valid older record; the explicit byte layout is padding-independent; the size is pinned by `_Static_assert` | Single file overwritten in place; a struct dump |
| DD-35 | Restored entries are ORPHANS: dead owners dropped, other-boot records ignored, same-pid same-parameter re-admission adopts | Never forget a running load (over-commit), never keep a dead one forever, never count one twice | Restore everything as owned; start empty |
| DD-36 | Every ledger change is persisted before the client's write returns | An acknowledged admission must survive a restart | Periodic snapshots |
| DD-37 | A separate `irqf-supervisor` above the guard, with a pure, unit-tested policy FSM; it never writes the latch record | Keeps process evidence apart from device evidence; the policy is testable without processes | Guard supervising itself; supervisor writing the record |
| DD-38 | RECOVERING stops the orphaned driver (SIGTERM, 2 s, then SIGKILL) before restarting | The EXCLUSIVE attach of vector 153 would block a new driver; SIGTERM gives an orderly quiesce | Killing at once (L-25); leaving the orphan running |
| DD-39 | Guard exit 3 (its own give-up) and exit 2 (config) are final for the supervisor | No restart loops stacked on restart loops | Restart on any exit |
| DD-40 | tty access through a pty bridge to the system devc-pty, not a home-made termios | Real QNX line discipline; io-char is unavailable (BLOCKED) | Pretending a resmgr is io-char; reimplementing termios |
| DD-41 | termios → PL011 as one 64-bit atomic word (generation, packed format) plus a pulse; applied only by the handler in phase SERVICE; unsupported formats refused | I3 single register owner; no torn configuration; a crash while reprogramming counts as device evidence | Bridge threads writing registers; a mutex |
| DD-42 | `pl011_setup` flushes the FIFOs if BUSY persists; in loopback a 1-byte self-test runs at start and at each probe | D14: a stranded FIFO made start-up impossible; the self-test proves the transmitter shifts before trusting it | Refusing to start (old behaviour) |
| DD-43 | Saturating arithmetic for every deadline and budget product (G1–G3) | Wrap would turn "never" into "now" | Assuming bounded configuration |
| DD-44 | Statistics in fixed memory (4096 samples per series, nearest-rank percentiles at exit) | No allocation in the handler; percentiles honest about their sample (L-44) | Unbounded vectors; online approximate quantiles |
| DD-45 | tau stays 250 µs, burst 4, k_defer 8; ClockPeriod unchanged | Measured: no false positives at maximum traffic; containment is tick-bound, so tau does not set its speed (REAL_TIME_PERFORMANCE_RC2 §5) | A smaller tau; a smaller tick (forbidden) |
