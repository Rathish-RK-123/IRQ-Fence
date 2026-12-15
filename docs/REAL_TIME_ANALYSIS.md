# Real-time analysis (RC1)

Every parameter below is either **[M]**, measured on the target (QNX 8.0.0, Pi 4 at 1.5 GHz, build 25), with its evidence file, or **[C]**, a configuration value from source. Anything else is marked **[A]** (assumption). No claim of sub-millisecond timer precision is made.

## 1. Platform timing parameters

| Symbol | Meaning | Value | Source |
|---|---|---|---|
| P_tick | ClockPeriod (read, never changed) | 1,000,000 ns | [M] `evidence/rc1/T_timing_characterisation.txt`, TM in `FINAL_regression_rc1_build25.txt` |
| L_t | One-shot timer lateness (250 µs request), TIMER_PRECISE | min 683, mean 749.7, p99 772.8, max 775.9 µs (n=2000) | [M] TM |
| L_t' | Same without TIMER_PRECISE | mean 749.5, p99 772.1, max 780.9 µs | [M] TM |
| L_t,load | Timer lateness inside the driver under 4-core load (FIFO 20) | mean 702–712, max 960–972 µs | [M] S1L |
| c | Measured service-pass cost (UART read/write plus FSM) | mean 2.49–2.54 µs, max 5.5–7.7 µs | [M] R3, `evidence/hw/FINAL_regression_set_6.txt` |
| tau, B | Token period and burst | 250 µs, 4 | [C] `irqf_cfg_defaults` |
| K | Holds in window before quarantine (`k_defer`) | 8 | [C] |
| W | Hold window | 20 ms | [C] |
| S | Strikes to LATCHED | 5 | [C] |
| b_i | Backoff after strike i | 100·2^(i−1) ms, capped at 5 s | [C] |
| T_p | Probe duration | 100 ms | [C] |

**Conclusion on precision:** timers fire on the 1 ms tick, so L_t ≈ 0.75 ms on average whatever was requested. TIMER_PRECISE made no measurable difference (D6, TM). The design therefore treats each deferred timer as delivered at most L_max ≈ 1 ms late.

## 2. Containment latency (stuck interrupt source)

In a storm, each IRQ that finds no token is a *hold*. The hold arms a timer for the next token, and that timer fires about L_t later. A pass then services and unmasks, and the stuck source re-asserts at once. Holds are therefore spaced by about one timer delivery, and quarantine happens on the K-th hold inside W:

  T_contain ≈ K · (L_t + c + d_irq)

where d_irq is the unmask-to-IST delay, a few µs [A]: it is negligible next to L_t. With K = 8 and L_t ≈ 0.75–0.80 ms this predicts **≈ 6.0–6.5 ms**.

| Run | Measured T_contain (first IRQ → MASK + SOURCE_OFF) | Evidence |
|---|---|---|
| S1 idle ×3 | 6.424, 6.414, 6.435 ms | build 25 regression |
| S1L 4-core load ×3 (FIFO) | 6.434, 6.428, 6.439 ms | build 25 regression |
| S1L load, `-S 11` | 6.431 ms | build 25 regression |
| U1 as uid 1000 | 6.439 ms | build 25 regression |

The prediction matches. Passes per episode ≈ B + T_contain/tau = 4 + 6.43/0.25 ≈ 29.7; measured 145–147/5 ≈ 29.

**Detection condition:** the K holds must fall within W, so K · L_max < W, that is 8 × 0.97 ms ≈ 7.8 ms < 20 ms. This holds with a 2.5× margin under load. If timer lateness ever exceeded W/K = 2.5 ms, storms would no longer be detected. That is exactly what D13 produced: under sporadic scheduling with low priority 8, lateness reached 10.75 ms and nothing was ever contained (`evidence/rc1/T_load_defect_full_output.txt`).

**CPU cost bound during an episode:** U_storm ≤ (passes × c_max) / T_contain = 29 × 7.7 µs / 6.43 ms ≈ **3.5 %** of one core, plus kernel IRQ entry for about 30 IRQs (not measured [A]). After containment the line is masked and the source is off, so the cost is 0 until the probe.

## 3. Time to latch

  T_latch ≈ Σ_{i=1..S−1} b_i + (S−1) · (probe start + T_contain) + T_contain
      ≈ (100 + 200 + 400 + 800) ms + 5 × 6.4 ms ≈ **1.53 s**

This is consistent with the S2 transition trace (PROBING at +1066 ms, then 5 strikes reached inside the 3 s run). A probe that stays clean for T_p = 100 ms returns the device to ARMED (S2: PROBING at +1066.7 ms, ARMED at +1129.8 ms).

## 4. Persistence (outside the containment path)

The record is fsynced *after* containment: persisted at 28.7–31.1 ms after the first IRQ, which is about 22–25 ms after containment ([M] S1, S1L). Under least privilege the mean was 30.64 ms and the max 45.24 ms (D3, build 24). Persistence does not delay containment.

## 5. Legitimate traffic is not penalised

Token rate = 1/tau = 4000 passes/s. R2 (20 IRQ/s) and R3 (40 IRQ/s) are 0.5–1 % of that: measured 0 holds and 0 quarantines ([M] R2, R3, I2, U1, C1). A real device would be wrongly governed only above about 4000 IRQ/s sustained, or with bursts larger than B = 4 within 1 ms.

## 6. Scheduling (D13)

| Policy | Under 4 busy loops at priority 10 | Verdict |
|---|---|---|
| SCHED_SPORADIC 20/8, 2 ms per 10 ms (old default) | 0 quarantines in 3 s; timer lateness 10.75 ms | **Unsafe**: low priority below the load |
| SCHED_FIFO 20 (new default) | Contained in 6.43 ms ×3; lateness max 0.97 ms | Safe |
| SCHED_SPORADIC 20/11 (`-S 11`, opt-in) | Contained in 6.43 ms | Safe *only* because 11 > 10. Must be configured above every competing priority |

Rule (DD-29): the IST must never be able to run below the priority of the load it governs. With FIFO the driver's own CPU use is bounded by the token bucket (§2), not by the scheduler.

## 7. Guard timing

The hang is detected at w + poll period: 1007–1008 ms for `-w 1000` ([M] H1, H2). SIGKILL escalation follows 200 ms after an ignored SIGABRT [C]. Crash restarts are immediate; 3 device-evidence crashes give LATCHED ([M] S3).

## 8. Limits of this analysis

- Kernel interrupt latency (from the GIC to the IST) was not measured directly; there is no oscilloscope or GPIO toggle. The "unmask → IRQ re-delivery" figure of about 1383 µs (R3) reflects the PL011 RX timeout and FIFO level, not kernel latency.
- Only one IRQ source (PL011 UART2 in internal loopback) was exercised. External line noise was not tested.
- These results are from QNX **8.0.0**. The 8.0.5 target named in the directive was not available.
