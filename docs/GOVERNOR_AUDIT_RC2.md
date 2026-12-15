# Governor Audit (RC2 Phase 4)

Scope:
- Re-read `core/irqf_fsm.c`, `core/irqf_bucket.c` and `core/irqf_record.c` (the RC1 governor).
- Re-read the parts of `qnx/irqf_drv.c` and `guard/irqf_guard.c` that feed them: option parsing, timer handling, the probe path.

Method: line-by-line reading for arithmetic overflow, wrap-around, division by zero, late and stale timer handling, and state-machine cells; then `cc --analyze` / `scan-build` (Phase 5). **Every defect fixed has a regression test that fails on the old code.** The tests are in `tests/test_core.c` and are run on the target in every build (395/395, build 29).

## 1. Defects found and fixed

| Id | Where | Defect | Reachable? | Fix | Regression test |
|---|---|---|---|---|---|
| **G1** | `irqf_fsm.c` `backoff_for()` and every `now + interval` deadline | `b *= 2` wraps to **0** when `b ≥ 2^63`, giving a zero back-off: a probe due *immediately* after a quarantine. `now + backoff` and `now + probe_ns` could also wrap to a time in the past | **Latent**: the driver does not expose the back-off bounds as options (defaults 100 ms / 5 s), but `irqf_cfg_t` is a library interface | Doubling is capped before the multiply (`b > max/2 ? max : 2b`); deadlines use `sat_add` (saturate at `UINT64_MAX`, i.e. "never") | `test_gov_rc2_overflow`: `backoff_min = 2^63`, `max = UINT64_MAX`, strike 2 → **`deadline == UINT64_MAX`** (old code: `deadline == now`) |
| **G2** | `irqf_bucket.c` `irqf_bucket_next_token()` | `epoch + tau` wraps near the end of the 64-bit clock, so the "next token" time lies in the past and the timer is armed for an immediate re-check | Latent (needs about 584 years of uptime, or a corrupted epoch) | Saturating add | same test: `next_token(UINT64_MAX-10) == UINT64_MAX` |
| **G3** | `irqf_fsm.c` `irqf_budget_check()` | `c + c_o` and `n·(c + c_o)` could wrap to a small demand and **pass** the start-up budget check. `tau == 0` divided by zero | Latent from the CLI (`-t` ≥ 1 µs); reachable by a library caller | `tau == 0` → refuse; saturating add and a checked multiply; the demand reported is `UINT64_MAX` | `budget_check(c = c_o = UINT64_MAX/2)` → refused with demand `UINT64_MAX`; `tau = 0` → refused |
| G4 | `guard/irqf_guard.c` `-r` | `atoi()` accepted `-r abc` as 0 (no restarts) and negative values | Yes (operator input) | Strict `strtoul` with range 0..1000; `-w` ≤ 600000 ms | Target S0: `irqf-guard -r abc` → rc 2 with a reason (`FINAL_supervisor_build29.txt`) |
| G5 | `qnx/irqf_drv.c` `-u uid:gid` | The analyser path: `e1` is NULL if `strtoul` was never reached. A false positive in practice (the guard precedes it), but the code relied on that ordering | No | Explicit `e1 == NULL` check | Static re-analysis clean (`P5_static_analysis_rerun.txt`) |
| **D14** | `uart/pl011.c` `pl011_setup()` | Bytes stranded in the TX FIFO of a **disabled** PL011 keep `FR.BUSY` set forever. Builds ≤ 26 then refuse to start ("stayed BUSY") until the hardware is reset | **Yes, observed on hardware** (L13, run 1) | If BUSY persists, flush the FIFOs (`LCRH = 0`, which clears FEN) and retry. In loopback the driver runs a **one-byte self-test** (≤ 5 ms) at start and at every probe; failure at start exits with a D14 message; failure at a probe is counted (`selftest_fail`) | `tests/hw/rc2_d14_stranded_fifo.sh`: `pl011-clkprobe strand` reproduces the state; build 25 → "stayed BUSY", build 27/29 → recovers, self-test 84.5 µs ×5 (`FINAL_d14_stranded_fifo_build29.txt`) |

## 2. Properties re-verified (no change needed)

| Property | Check | Test |
|---|---|---|
| No token is ever created early (T1/G2) | `refill` credits whole tau periods only and keeps the fraction; a clock that goes backwards credits nothing | RC1 H1/H2 plus the 50-seed sliding-window simulation (in the 395) |
| A **late** timer (tick-bound QNX: ~750 µs late, measured) still serves a held pass with a valid token and does not count as early | `on_timer` re-checks the bucket at the actual time | `test_gov_rc2_late_and_stale`: timer 5 ms late in DEFERRED → SERVICE, ARMED, `u1_violations == 0`, `kmask == 0` |
| A **stale** timer pulse (queued before a stop or state change) does nothing | Deadline match (N1, DD-06) | same test: pulse after stop → no flags, `stale_timers + 1` |
| Mask/unmask pairing (U1) | Action flags are computed in one place | `u1_viol = 0` in every RC2 hardware run (timing, storms, X6) |
| Strike counting and latch after 5 | Unchanged | X6: 4 latch episodes and 3 RESETs, each latched after the configured strikes |
| Clean timer (60 s) | `now ≥ armed_since` guard prevents unsigned underflow | RC1 H5 |
| Record codec: 2 CRC copies, newest seq wins, both corrupt → LATCHED | Unchanged | X7: both mirrors corrupted → LATCHED, reason 6 |
| Format re-application after a probe (new RC2 path) | `g_fmt_packed` is re-applied after `pl011_setup` in the probe | P5/P6 then P12 (format kept until the latch) |

## 3. Tau re-evaluation (summary; details in `REAL_TIME_PERFORMANCE_RC2.md` §5)
tau = 250 µs, burst 4, `k_defer` 8 **are kept**:
- The measured service time is p99 5.4 µs and max ~8 µs, so a tau of 250 µs bounds the CPU used by passes at ≤ about 3.2 % even in the worst case.
- Legitimate 115200-baud traffic at 32-byte FIFO thresholds produces about 720 IRQ/s (~1.39 ms apart), far below 1/tau = 4000/s. There were 0 false quarantines across X3/X5 (118 KB of bursts, 60 s at full rate).
- Because the platform timer is tick-bound (1 ms ClockPeriod, ~750 µs late), a held pass is re-served about one tick later regardless of tau. Lowering tau would not make containment faster: containment time (~6.35 ms) is dominated by the `k_defer` = 8 holds × ~0.8 ms.
- The system clock period was **not** changed (directive).
