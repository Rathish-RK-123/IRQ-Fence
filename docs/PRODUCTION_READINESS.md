# Production readiness

An honest statement of what is ready, what was validated, and what a product team still has to do before IRQ-Fence governs a production driver. Branch `feature/qnx-native-independent`, API version 2.

## 1. Ready (implemented and tested)

| Area | State | Evidence |
|---|---|---|
| Portable core (token bucket, FSM, registry, config) | strict ISO C11, no OS headers, 534 tests | `build/build_portable.sh`, `irqf-test-fw` |
| Integration service `irqf-svcd` | separate process, owns no interrupt, fault records, identity checks, heartbeat lease, service timeout, fault history | `irqf-test-qnx` 95, `irqf-test-rdi` 160 |
| Client library (static + `.so.2`) | thread-safe connection, reconnect, `irqf_client_execute` | `irqf-test-rdi` |
| Independent sample driver | resource manager, owns its interrupt, full lifecycle, fail-safe on service loss | `irqf-test-rdi` [SYNTHETIC]; `sample_driver_pl011_hw.sh` [RHI] |
| Deployment package | install to any prefix, build drivers from it, start/stop scripts | `tests/qnx/package_install_test.sh` |
| RC2 (OWNED, devc-irqf on PL011) | unchanged behaviour on the branch | `rc2_hw_extended.sh`, `host_pl011_hw.sh`, `irqf-test-core` 395 |

## 2. Validation boundary

- **One target:** Raspberry Pi 4B, QNX 8.0.0, AArch64, QNX clang 22.1.8, native build. No QNX 8.0.5, 7.x or x86_64. No SDP cross-build (no SDP was available; `make CC=qcc` in the sample Makefile is untested).
- **One real interrupt:** PL011 UART2 (vector 153) in internal loopback. No external wiring, no physical storm; hardware storms are an injected stuck cause on the real line.
- **Drivers:** the sample driver and the mock drivers, all written in this project. No third-party or production driver (no io-char, io-sock, block or USB driver) was integrated.
- **Timing:** short runs (seconds to minutes), one board; no soak, no kernel interrupt-entry latency measurement, no worst-case analysis of `irqf-svcd` under load.
- **Not integrated:** HAM (High Availability Manager), boot-time start, secure policies (`secpol`) / ability-restricted service.

## 3. Before production use

1. **Integrate the real driver.** Add the client calls to the driver's interrupt thread (pattern: `examples/qnx/irqf_sample_driver`), keep the heartbeat in that thread, implement idempotent mask/unmask and a bounded service pass. Decide the driver's own fail-safe behaviour when the service is unavailable (mask, or run ungoverned with its own limits) — that is a safety decision IRQ-Fence cannot make.
2. **Tune policy per device** (`tau_ns`, `burst`, `k_defer`, `hold_window_ns`, backoff, strikes, `heartbeat_ns`, `svc_timeout_ns`) from measured legitimate peak traffic; validate with X5-style false-positive runs (no quarantine at maximum legitimate load).
3. **Supervise the service.** Start it under HAM or the system's supervisor; drivers already survive its restart (fault records, reconnect), but nothing restarts it automatically.
4. **Restrict privileges.** Run `irqf-svcd` with only the PATHSPACE ability; restrict the sample-style resource manager commands (they are fault injection, root only) or remove them from a production driver.
5. **Soak and timing.** Hours-long runs on the target hardware, worst-case `irqf-svcd` response under all registrations, kernel latency with the target's tools.
6. **Second target.** Build and run the package on the product's QNX version and architecture; run `irqf-test-rdi` and `package_install_test.sh` there.

## 4. Known limitations

`docs/KNOWN_LIMITATIONS.md` (framework rows L-51 … L-66). The most relevant:
- the service can only govern a driver that integrates; it cannot see or mask another driver's interrupt (by design);
- hang detection is a lease on messages: a driver that heartbeats from a thread other than its interrupt thread defeats it;
- one receive thread, 32 registrations per service instance;
- OBSERVED mode is advisory only.
