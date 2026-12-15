# Knowledge Extracted from the Reference Books

Only books actually read are used (see BOOK_INVENTORY.md). All content is paraphrased; nothing is reproduced at length.

Authority rule (directive):
1. Official QNX 8.0.5 docs.
2. Installed SDP headers and libraries.
3. BSP source.
4. Books.
5. General practice.

No book is used as a source for any QNX API. B1 predates QNX 8 and is not about QNX. B2 is an application-level QNX guide from 2015.

## B1: Barr, *Programming Embedded Systems in C and C++* (1999)

| ID | Concept (paraphrased) | Book location | Relevance to IRQ-Fence |
|---|---|---|---|
| K1 | The driver hides the hardware. Only the driver touches the peripheral's registers, and its ISR belongs to the driver | ch. 7, device-driver philosophy | I3: single register owner; the HAL is the only IMSC writer |
| K2 | Overlay a struct of `volatile` fields on memory-mapped registers, so the compiler cannot cache or reorder accesses | ch. 7 | `pl011_t.regs` is `volatile uint32_t *` |
| K3 | Develop a driver in stages: polling first, interrupts last, testing each stage | ch. 7 | Probe ID → loopback poll → interrupt path; HARDWARE_ADAPTATION bring-up order |
| K4 | CRC by table lookup; CCITT polynomial 0x1021 with initial value 0xFFFF; store the checksum at a known location and verify on read | ch. 6 | Latch record CRC-16 (`irqf_record.c`); check value 0x29B1 |
| K5 | Memory tests and verifying stored data integrity before trusting it | ch. 6 | Record load rejects bad magic/version/CRC; corruption → LATCHED (DD-07) |
| K6 | Watchdog timers recover a hung system, but they need a liveness signal that cannot be faked by a stuck loop | ch. 7 sidebar | I4 heartbeat design; guard respawn (HAM not yet integrated) |
| K7 | Interrupt latency and the trade-off between polling and interrupts; keep ISRs short | ch. 5 & 8 | Event-delivered IST, bounded drain of ≤32 bytes per pass |
| K8 | Shared data between an ISR and other code: race on read-modify-write of a shared register; protect or serialise | ch. 9 | All register writes come from one thread; no RMW of IMSC from two contexts |
| K9 | Priority inversion, and priority inheritance in a mutex | ch. 8 | Pulse-only communication, so there is no mutex in the IST path. `_NTO_CHF_FIXED_PRIORITY` (if present) avoids priority float |
| K10 | Real-time behaviour means bounded worst case, not average speed | ch. 8 | T1 bound and start-up budget check |
| K11 | Cross-compile on the host; build tools target the embedded processor; debugging on target | ch. 3–4 | Build on Windows with `qcc`, never on the Pi (BUILD_GUIDE) |
| K12 | Measuring stack use by painting the stack | ch. 10 | Planned for E3 measurement (not implemented) |
| K13 | Circular buffers for serial drivers | ch. 9 | `pl011_t.rxq` ring |

## B2: QNX SDK for Apps and Media 1.1 *User's Guide* (2015)

| ID | Content | Relevance |
|---|---|---|
| K20 | Tour of a reference image with HTML5/Qt sample apps (Browser, Media Player, Camera, etc.) | None for interrupts or drivers |
| K21 | PPS (Persistent Publish/Subscribe) objects under `/pps`, with access controlled by `authman` | Possible future telemetry export path. Not used: PPS presence on the Pi's QNX 8 image is unverified |
| K22 | The guide uses `mount -uw` to make a read-only partition writable before editing files | Recorded as an action we must **not** take without approval (filesystem change) |

**Conclusion:** B2 supplies no QNX 8 kernel facts. QNX facts in this project rest on the proposal's own citations. Every call is flagged in API_REFERENCE.md for verification against SDP 8.0.5 headers at gate Q1.

## RC1 additions (2026-12-15): from pages actually read in B3, B5 and B6

These are paraphrased; nothing is reproduced at length. The page references are the printed page numbers.

| ID | Source | Content | How IRQ-Fence uses it |
|---|---|---|---|
| K30 | B5 p.114 | A shared variable touched by both an interrupt context and a task is a critical section, and even a Boolean is unsafe unless the change is atomic. Masking the interrupt costs system latency | The IST and the I/O thread share only C11 atomics (ring head/tail, `state`, heartbeat) and the seqlock. No interrupt masking is used for mutual exclusion |
| K31 | B5 p.115 | Priority inversion: a medium-priority task can block a high-priority task that waits on a low-priority owner | Pulses only on the IST path, with no mutex. **D13 is the same class of failure:** the sporadic low priority (8) fell below the load (10), so containment was starved. Fixed by the FIFO default |
| K32 | B5 pp.116–118 | Behaviour as an explicit state machine (states, events, transitions) | `core/irqf_fsm.c`: ARMED/HOLD/QUARANTINE/PROBING/LATCHED with a transition trace |
| K33 | B5 p.137 | Interrupts add per-event overhead and non-determinism. Use them where events are time critical, and design for their cost | Token bucket per IRQ and per-pass byte limit; containment budget measured (c ≤ 7.7 µs) |
| K34 | B5 p.138 | A 1 ms system tick is the common choice and limits time-based events | ClockPeriod measured at 1,000,000 ns; timers about 750 µs late; the bucket tau is chosen ≥ the tick (REAL_TIME_ANALYSIS) |
| K35 | B5 pp.143–144 | A watchdog is for unrecoverable hangs. Service it in one place that proves the whole loop progresses, not from a timer interrupt or delay routine; aim to fail safe | Heartbeat incremented once per main-loop pulse, never from a timer. The guard escalates SIGABRT, then SIGKILL; hangs inside SERVICE count as device evidence, leading to LATCHED (fail safe) |
| K36 | B5 pp.188–189 | Version and checksum anything stored or exchanged, so corruption or incompatibility is detected | Latch record: magic, version and CRC-16/CCITT-FALSE. A corrupt record makes the driver start LATCHED (S4: reason 6) |
| K37 | B3 pp.315–316 | Interrupt-handling driver duties: startup, shutdown, enable, disable, servicing. Interrupts can be level or edge triggered | Driver lifecycle: attach → source on, quiesce (IMSC = 0) on shutdown or crash, mask/unmask per FSM. The PL011 line is level-sensitive (a stuck source re-asserts), which is why the source itself is switched off on containment |
| K38 | B3 p.319 | Priority-based interrupt schemes: lower-priority interrupts are masked while higher ones are serviced | Supports keeping the IST at a fixed real-time priority above ordinary load (DD-29) |

## RC2 additions (2026-12-15): further pages actually read in B5

Pages read for RC2 (printed numbers; PDF page = printed + 15): ch. 6 pp. 182, 183, 185; ch. 7 p. 210; ch. 10 pp. 295, 296. Paraphrased, nothing reproduced at length. B5 = E. White, *Making Embedded Systems*, O'Reilly, 2011.

| ID | Source | Content (paraphrased) | How IRQ-Fence uses it |
|---|---|---|---|
| K39 | B5 ch. 6 p.183 (warning box) | Without a power-of-two size, ring indices need modulo arithmetic, which is slow and unsuitable for interrupt context | `IRQF_RING_SIZE` 4096 with `_Static_assert` power of two; indices are masked, never divided |
| K40 | B5 ch. 6 p.182 (sidebar on two's complement) | With a power-of-two size, `(write - read) & (size-1)` gives the correct fill level even after an index has wrapped, because the mask removes the sign | `irqf_ring.c`: free-running `uint32_t` indices, `h - t` is the fill level across wrap (unsigned wrap is defined in C) |
| K41 | B5 ch. 6 p.183 | Only the final index store must be atomic. A full buffer forces a choice: reject new data or drop old data; decide how the system should fail when it falls behind | Indices are `_Atomic` with release stores. `put` rejects what does not fit and reports the count; TX applies back-pressure, RX drops **and counts**. X4 proves the accounting closes |
| K42 | B5 ch. 7 p.210 | Do not erase the only good image before the new one is complete and verified: a power loss in that window is catastrophic | Ledger persistence: write `.tmp`, fsync, atomic rename, A/B slots with sequence numbers, so a good older record always survives (LEDGER_PERSISTENCE §2.3) |
| K43 | B5 ch. 10 pp. 295–296 | A watchdog must keep being serviced through idle and sleep states (or deliberately disabled with that trade-off understood); otherwise the fail-safe either trips falsely or is lost | The guard keeps beating its supervisor heartbeat *while it sleeps in back-off* (`sleep_beating`, 20 ms chunks), so back-off is never mistaken for a hang; a real stop (SIGSTOP) is detected (S6) |
| K44 | B5 ch. 6 p.185 | With hardware FIFOs, data is shifted out only when the transmitter is available; check the status register before acting on data | PL011 `FR.BUSY` / FIFO handling, D14 flush when BUSY persists, and a one-byte loopback self-test before trusting the transmitter |
| K45 | B5 ch. 10 p.295 | More interrupts can arrive while handlers run; re-check the cause before going back to sleep | The handler drains up to one full FIFO (≤ 32 B) per pass; a level-sensitive source that is still asserted is re-delivered at once after unmask (storm: median 1.1–3.5 µs), which the governor counts |
