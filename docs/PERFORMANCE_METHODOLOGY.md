# Performance methodology and measured results (hardening pass)

Every figure on this page was measured on a single target: a Raspberry Pi 4B running QNX 8.0.0 on AArch64. It has 4 CPUs and a 1 ms tick, and the build is native QNX clang 22.1.8 at -O2. The measurements were taken on 2026-12-15, during one boot. They describe this board, this image and these conditions only. No result here is a worst-case bound.

## 1. What is measured, and where the clock comes from

| Segment | Clock | Side | Tool |
|---|---|---|---|
| Kernel delivers interrupt (INT_DELIVER, vector 153) → driver thread holds the pulse | kernel trace timestamps (ClockCycles, 54 MHz) | kernel → user | tracelogger + `tools/irqf_kev_latency.c` |
| Pulse → service decision (event IPC round trip) | kernel trace, user events inserted by the driver (`-t`) | user | same |
| Decision → directives carried out (service + report) | kernel trace | user | same |
| Client call round trips (`irqf_client_event`, `irqf_client_service_done`) | `ClockCycles()` in the client | user | `tests/qnx/bench_integration.c` |
| Service handling time per message (receive → reply, including record writes) | `ClockCycles()` in `irqf-svcd`, ring of the last 65 536 messages | user | `irqf-svcd` stop line |
| Record write (write + fsync) | `ClockCycles()` around `irqf_mirror_save` | user + storage | `irqf-svcd` stop line (`persist_ns_max`) |
| Service CPU time | `CLOCK_PROCESS_CPUTIME_ID` | — | `irqf-svcd` stop line |
| Memory | `pidin mem` code/data/stack before and after | — | `bench_run.sh`, `soak.sh` |

**Not measured.** The time from the device asserting its interrupt to kernel entry. A kernel trace starts at the kernel's own event. Measuring the time before it needs an external instrument, such as a GPIO toggled in the handler and an oscilloscope. **IRQ-Fence makes no claim about interrupt-entry latency.**

Every percentile table reports min, p50, p95, p99, max and the sample count n. Percentiles come from the full sorted sample set of the run, with no binning. They are recorded together with the run conditions: thread count, rate, duration and storage.

## 2. Real interrupt path (PL011 UART2, internal loopback, vector 153)

`adapters/rpi4_pl011/tests/hw/latency_trace_pl011.sh` ran on an idle system. The driver had one registration and served 300 interrupts. The trace was class-filtered and sorted by time, and every event was matched (0 unmatched, 0 out of sequence). The console interrupt (0x7d) was not touched, and vector 0x99 was free before and after the run.

| Segment (µs) | n | min | p50 | p95 | p99 | max |
|---|---|---|---|---|---|---|
| kernel delivery → driver has the pulse | 300 | 11.15 | 16.28 | 22.93 | 28.57 | 42.07 |
| pulse → service decision | 300 | 13.74 | 23.72 | 38.00 | 45.93 | 49.13 |
| decision → directives carried out | 300 | 18.83 | 25.48 | 46.35 | 51.65 | 65.50 |
| **kernel delivery → directives carried out** | 300 | 46.43 | 66.13 | 105.98 | 107.22 | 121.61 |

The kernel trace itself has a cost. Each user event is a kernel call. The trace-off run (§3, 1 thread) has a client round trip of p50 7.7 µs.

## 3. Service under load: one receive thread, up to 32 registrations

`tests/qnx/bench_run.sh` gives each thread its own connection and registration. The state directory is on the SD card.

**Paced, 1000 events/s per thread, 5 s.** Every event gets a SERVICE grant: 0 holds, 0 errors.

| Threads | msgs/s to the service | event RTT p50 | p95 | p99 | max (µs) |
|---|---|---|---|---|---|
| 1 | 2 000 | 7.7 | 19.3 | 20.4 | 28.5 |
| 4 | 7 998 | 34.3 | 64.3 | 72.8 | 91.8 |
| 16 | 32 000 | 85.2 | 167.9 | 211.5 | 375.6 |
| 32 | 63 988 | 179.5 | 249.2 | 297.3 | 565.5 |

**Unpaced (saturation), 3 s.**

| Threads | msgs/s total | event RTT p50 | p99 (µs) |
|---|---|---|---|
| 1 | 144 980 | 6.8 | 7.8 |
| 4 | 79 664 | 49.0 | 76.5 |
| 16 | 79 440 | 197.1 | 239.1 |
| 32 | 77 720 | 403.8 | 532.1 |

**Conclusions**
- One receive thread saturates at about 78–80 k msgs/s once several connections compete. A single client reaches about 145 k msgs/s.
- Latency grows linearly with the number of active registrations, because requests queue.
- At 32 × 1 kHz there is still headroom.
- The registration limit was **not** raised. Nothing measured needed it, and §4 dominates the tail.

**Memory.** `irqf-svcd` had code 1332 K and data 472 K both before and after about 1.68 million messages. The data size did not change.

## 4. Record writes stall every driver (L-68)

A quarantine, latch or unregister writes the fault record durably (write + fsync) *before* the directive is sent. The write runs in the single receive loop.

| Measurement | Value |
|---|---|
| record write max (bench, 307 writes) | 230.7 ms |
| record write max (soak, 23 writes) | 61.2 ms |
| operator quarantine → reply, 200 cycles | p50 32.9 ms, p95 130.6 ms, p99 188.9 ms, max 232.4 ms |
| operator quarantine → back to ARMED (2 ms backoff + 2 ms trial) | p50 51.0 ms, p99 239.0 ms |
| pulse → directives fetched by the driver | p50 11.4 µs, p99 12.7 µs |
| `service_done` RTT max while another registration was being written | 97 ms (paced 32), 1.15 s (unpaced teardown: 32 unregister writes) |

Containment is not delayed by this. The driver masks its own line when it is told to hold, and a line stays masked while an event is held. Only the *service's replies* to other drivers are delayed. This page records the trade-off: it was measured, and the behaviour was not changed.

## 5. Endurance: 30-minute soak (`tests/qnx/soak.sh 30`)

The soak ran 8 drivers for 187 cycles:
- a storm on one driver every cycle (187 storms);
- a driver crash and restart every 3rd cycle (62 crashes);
- an `irqf-svcd` SIGKILL and restart every 10th cycle (18 kills).

| Check | Result |
|---|---|
| final state | 8/8 registered, 8/8 ARMED |
| driver d0 (never restarted) | data 184 K → 184 K, fds 8 → 8; 293 623 events, 0 errors, 18 reconnects after the 18 service kills |
| `irqf-svcd` (last instance) | data 472 K, 7 fds, constant |
| handle time (last instance, n = 65 536) | p50 4.6 µs, p99 15.0 µs, max 39.3 ms (a record write) |
| stray processes after the run | 0 |

**Limitations**
- The soak is 30 minutes long, not hours.
- It ran on one board and one boot.
- The storms were synthetic, on the sample driver's synthetic source.

## 6. Repeating the measurements

```sh
sudo -n sh tests/qnx/bench_run.sh out/fw > bench.txt                      # ~1 min, no hardware
sudo -n sh tests/qnx/soak.sh 30 out/fw > soak.txt                         # minutes as argument
sh adapters/rpi4_pl011/tests/hw/latency_trace_pl011.sh > latency.txt      # Pi 4 only, vector 153 must be free
IRQF_BENCH=1 IRQF_SOAK_MIN=30 IRQF_HW=1 sh tests/run_all_validation.sh    # all of it, with a report
```

Record the following with every result:
- `uname -a`;
- the CPU load before the run (the bench prints it);
- the storage that holds the state directory;
- whether a kernel trace was running.
