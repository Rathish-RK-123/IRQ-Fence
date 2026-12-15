# Real-Time Performance (RC2 Phase 6)

Build 29, Raspberry Pi 4B, QNX 8.0.0, ClockPeriod 1 ms. **The clock period was read, never changed.**

Evidence:
- `evidence/rc2/FINAL_timing_build29_run2_harness_H2.txt` (run 2, primary).
- `FINAL_timing_build29.txt` (run 1, kept).
- `P6_timing_distributions_build28.txt` (build 28).
- Script: `tests/hw/rc2_timing.sh`.

## 1. What these numbers are, and are not
- All values are **user-space observations**, taken with `CLOCK_MONOTONIC` (`ClockCycles`-based) inside the devc-irqf handler thread (SCHED_FIFO 20) or in `irqf-timing`.
- "Pulse receipt" is when `MsgReceivePulse` returned in the handler. It is **not** the kernel's interrupt entry. The kernel → pulse delivery latency is **not measured**: the image has `tracelogger` and `<sys/trace.h>`, but no `traceprinter`, no `libtraceparser` and no `<sys/traceparser.h>`, so kernel trace events cannot be decoded on the target (`P0_trace_tools_and_pidin_visibility.txt`). **No kernel interrupt latency is claimed.**
- **Delivery observations and handler execution are reported separately:**
  - *Service pass* is CPU work inside the handler: register access plus the FSM.
  - *Pulse → service start* and *pulse → unmask done* are user-space dispatch.
  - *Unmask → next IRQ pulse* is a **delivery observation**. It includes the time the UART needs to produce the next interrupt, so it is dominated by the traffic pattern, not by the kernel.
- Percentiles are nearest-rank over the stored samples. The statistics module keeps the first 4096 samples per series (fixed memory, no allocation in the handler). When n > 4096 the line says "(percentiles over the first 4096)", while min/mean/max cover all n. This affects only C2c.

## 2. Timer reference (C0, `irqf-timing`, 2000 one-shot timers of 250 µs)

| Timer | n | min | mean | p50 | p99 | max (µs, lateness past the 250 µs deadline) |
|---|---|---|---|---|---|---|
| TIMER_PRECISE | 2000 | 186.1 | 749.4 | 749.8 | 758.5 | 769.0 |
| tick-based | 2000 | 182.9 | 749.5 | 749.9 | 756.8 | 765.6 |
| clock_nanosleep oversleep | 2000 | 123.3 | 749.6 | 749.9 | 753.4 | 757.5 |

**Interpretation.** Every timer fires at the next 1 ms tick boundary, so a 250 µs timer fires about 1 ms after it was armed (≈ 750 µs late). `TIMER_PRECISE` gives no improvement on this image. The governor's correctness does not depend on punctuality: a late timer re-checks the bucket at its real time, and the test `test_gov_rc2_late_and_stale` covers this.

## 3. Distributions per condition (run 2, µs)

| Condition | Series | n | min | mean | p50 | p95 | p99 | max |
|---|---|---|---|---|---|---|---|---|
| **C1 idle** (sentinel only) | service pass | 201 | 0.2 | 0.4 | 0.4 | 0.6 | 0.9 | 1.3 |
| **C2 traffic** 32 B / 50 ms | service pass | 601 | 0.2 | 2.5 | 2.7 | 5.3 | 5.4 | 5.5 |
| | pulse → service start | 400 | 0.2 | 0.5 | 0.5 | 1.3 | 1.7 | 2.3 |
| | pulse → unmask done | 400 | 3.9 | 5.6 | 4.4 | 9.4 | 10.2 | 10.5 |
| | *unmask → next IRQ (delivery obs.)* | 400 | 1375.3 | 1383.4 | 1384.0 | 1385.5 | 1385.9 | 1386.5 |
| **C2c maximum traffic** 100 KiB through the tty at line rate (percentiles over the first 4096) | service pass | 8864 | 0.3 | 5.8 | 5.7 | 14.2 | 17.9 | 35.6 |
| | pulse → service start | 8635 | 0.2 | 0.5 | 0.5 | 1.3 | 1.5 | 6.7 |
| | pulse → unmask done | 8635 | 2.3 | 8.3 | 7.9 | 18.6 | 22.1 | 41.6 |
| | *unmask → next IRQ (delivery obs.)* | 8635 | 1.4 | 1009.7 | 1375.6 | 1380.6 | 1381.5 | 18653.8 |
| **C3 storm** (synthetic stuck source) | service pass | 146 | 0.2 | 0.4 | 0.3 | 0.7 | 3.7 | 4.1 |
| | pulse → service start | 146 | 0.2 | 0.4 | 0.3 | 1.0 | 1.6 | 2.1 |
| | pulse → unmask done | 150 | 1.6 | 6.3 | 4.3 | 7.4 | 93.7 | 95.0 |
| | timer lateness (receipt − deadline) | 39 | 54.9 | 701.4 | 749.2 | 977.5 | 977.7 | 977.7 |
| | **containment pass** (pulse → mask + source off) | 5 | 0.4 | 0.6 | 0.6 | 0.7 | 0.7 | 0.7 |
| | latch record persistence (shm + mirror fsync) | 5 | 25494.6 | 27744.8 | 25524.0 | 33292.4 | 33292.4 | 33292.4 |
| | episode: first IRQ → mask + source off | 5 | 6328.4 | 6395.3 | 6330.5 | 6657.5 | 6657.5 | 6657.5 |
| | episode: first IRQ → record persisted | 5 | 31829.1 | 34143.7 | 31858.2 | 39953.4 | 39953.4 | 39953.4 |
| **C4 4-core load** (4 busy hogs), traffic | service pass | 601 | 0.2 | 3.6 | 5.1 | 5.4 | 5.6 | 5.8 |
| | pulse → service start | 400 | 0.2 | 1.3 | 1.3 | 2.0 | 2.3 | 2.9 |
| | pulse → unmask done | 400 | 4.0 | 9.1 | 9.1 | 10.6 | 11.2 | 11.6 |
| **C5 least privilege** (uid 1000 after attach), traffic | service pass | 601 | 0.2 | 2.4 | 2.7 | 5.3 | 5.4 | 5.6 |
| | pulse → service start | 400 | 0.2 | 0.4 | 0.3 | 0.9 | 1.4 | 2.2 |
| C5 storm as uid 1000 | containment pass | 5 | 0.6 | 1.0 | 1.1 | 1.1 | 1.1 | 1.1 |
| | episode: first IRQ → mask + source off | 5 | 6358.7 | 6513.9 | 6365.3 | 7119.1 | 7119.1 | 7119.1 |

**Containment repeatability, run 2:**

| Condition | Contained after (ms) | Persisted after (ms) |
|---|---|---|
| C3: 10 trials, idle system | 6.326 – 6.360 | 31.2 – 41.2 |
| C4: 5 trials, 4-core load | 6.343 – 6.363 | 33.9 – 37.5 |
| C5: as uid 1000 | 6.365 | — |

Run 1 gave the same ranges: 6.324–6.375 ms idle, 6.329–6.367 ms loaded.

## 4. Interpretation
1. **Handler work is small and bounded.** Service passes are p99 5.4 µs at normal traffic and p99 17.9 µs (max 35.6) at maximum traffic, where a pass drains up to a full 32-byte FIFO and feeds the bridge. The containment pass itself is ≤ 1.4 µs in every run. Everything is far below tau = 250 µs.
2. **Containment is unaffected by CPU load.** Four busy-loop hogs at default priority on all four cores shifted no containment time by more than about 0.03 ms. The handler runs SCHED_FIFO 20 above them. Effect of load: pulse → service start p99 1.7 → 2.3 µs; service-pass mean 2.5 → 3.6 µs (cache and memory contention).
3. **Containment time is tick-bound by design.** About 6.33 ms comes from burst 4 plus `k_defer` = 8 holds, each re-served at the next ~1 ms tick (timer lateness p50 ~749 µs). It is not service cost. Run 2's mean episode of 6.395 ms includes one 6.66 ms episode in which a hold's timer hit the late end of the tick (p95 977 µs).
4. **Latch persistence costs ~25–33 ms**, almost all of it `fsync` of the disk mirror. It happens **after** the source is already off and the line masked: persistence delays the record, not containment.
5. **The unmask → next IRQ observation** is ~1.38 ms with the 32 B / 50 ms generator and at line rate. That is the time for the UART to receive the next interrupt threshold's worth of bytes, so it is a property of the traffic. The C2c maximum (18.65 ms) is a pause in the writer and not a delivery fault. In a storm the median is 1.1–3.5 µs (the stuck source re-asserts at once) and p99 ~600 µs (held passes waiting for the tick).
6. **Least privilege costs nothing measurable.** C5 is within noise of C2 and C3.
7. **No false positives at maximum traffic.** C2c: 8635 IRQs, 102400 B in and out identical, 0 quarantines, 0 holds, 1 unproductive pass (an interrupt with nothing to drain; its cause was not determined. It is counted, and the run ended with strikes=0). X3 and X5 (Phase 7) add 118 KB of bursts and 60 s of full-rate generator traffic, also with 0 quarantines.

## 5. Re-evaluation of tau = 250 µs (unchanged, with reasons)

| Question | Measured basis | Conclusion |
|---|---|---|
| Is the CPU bound safe? | Worst service pass 35.6 µs (maximum traffic), typical ≤ 5.5 µs. Bound = c/tau = 35.6/250 ≈ 14 % worst case, ≈ 2.2 % typical, on one core | Safe within the 20 % ledger cap |
| Does legitimate traffic stay below 1/tau? | ~720 IRQ/s at 115200 baud, 32-byte FIFO thresholds; C2c 8635 IRQs while 100 KiB crossed in about 9 s | 4000/s ≫ 720/s: **no false positives (measured 0)** |
| Would a smaller tau contain faster? | Holds are tick-bound (~1 ms), and containment = burst + 8 holds ≈ 6.3 ms | **No.** Only `k_defer` or the tick would change it, and the system tick must not be changed |
| Would a larger tau hurt? | At 1 ms (= tick), legitimate bursts could start to be held | Keep 250 µs: 5.5× headroom over legitimate traffic, still a hard bound under a storm |

Decision: **keep tau = 250 µs, burst = 4, `k_defer` = 8**. A future platform with a finer tick should re-measure containment, since point 3 would no longer hold.

## 6. Limits of this report
- No kernel interrupt latency (no trace decoder, §1).
- Percentiles in C2c cover the first 4096 of 8864 samples.
- Only internal loopback was used. External UART timing and line errors need wiring (pending gate).
- The SCHED_SPORADIC budget-exhaustion path (E5) was not exercised. The driver runs SCHED_FIFO 20 by default.
- A single board, a single boot, runs of 10 s; no long-term (hours) latency soak.
