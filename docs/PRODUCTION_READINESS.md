# Production readiness

This page states plainly what is ready, what was validated, and what a product team still has to do before IRQ-Fence governs a production driver. It covers the branch `feature/qnx-native-independent`, API version 2, after the hardening pass of 2026-12-15.

**Verdict: NOT READY for production use.** It is ready for a pilot integration with one real driver on the product's hardware.

Passing unit and integration tests does not make IRQ-Fence production-ready. Three conditions for that are still open:
- a real production driver integrated and fault-injected on its hardware;
- the real boot sequence;
- the product's QNX release and architecture actually running the suites.

None of these is met (see §3).

## 1. Ready (implemented and tested on the reference target)

| Area | State | Evidence |
|---|---|---|
| Portable core (token bucket, FSM, registry, config) | strict ISO C11, no OS headers | `build_portable.sh`, `irqf-test-fw` 534/534 |
| Integration service `irqf-svcd` | separate process, owns no interrupt; fault records with a crash-safe **state index** (missing or corrupt records latch; the doubt is persisted; strict mode); duplicate instance refused; per-message timing statistics | `irqf-test-qnx` 95/95, `irqf-test-rdi` 203/203, `test_persistence.sh` 52/52 |
| Client library (static + `.so.2`) | thread-safe, reconnects, `irqf_client_execute` | `irqf-test-rdi` |
| Independent sample driver | resource manager, owns its interrupt, two fail policies (`safe`, `ungoverned` with a budget), kernel-trace markers | `irqf-test-rdi` T25; `sample_driver_pl011_hw.sh` (real PL011) |
| Modes | OWNED, DRIVER_MANAGED and OBSERVED tested. A failed MASK/SOURCE_OFF latches and is never reported as containment | T21, rdi groups, `QNX_DRIVER_INTEGRATION.md` §E |
| Liveness | heartbeat lease, service timeout, crash in SERVICE and in PROBE, service killed mid-SERVICE, 32-registration limit | T17, T18, T22, T24, T26 |
| Concurrency and endurance | 32 drivers × 1 kHz (p99 297 µs); saturation at about 80 k msgs/s; 30-minute soak with 62 driver crashes and 18 service kills, no leak | `PERFORMANCE_METHODOLOGY.md` |
| Real interrupt latency | kernel delivery → driver → service → done: p50 66 µs, p99 107 µs (n = 300, PL011) | `latency_trace.txt` |
| Deployment | package with checksums; install/upgrade/rollback with automatic rollback; boot entry point; start/stop | `package_install_test.sh`, `test_lifecycle.sh` 32/32 |
| Validation | one command with a machine-readable report (`tests/run_all_validation.sh`) | `evidence/hardening/validation/` |
| Security and privacy | tree and history scanned; addresses in the tree redacted | `SECURITY_AUDIT.md` |
| RC2 (OWNED, devc-irqf on the PL011) | unchanged; build-29 binaries untouched | RC2 evidence |

## 2. Validation boundary

- **One target.** Raspberry Pi 4B, QNX 8.0.0, AArch64, QNX clang 22.1.8, native build.
  - x86_64: compile-only, with the same ABI layout.
  - No SDP build, no QNX 8.0.5 or 7.x.
- **One real interrupt.** PL011 UART2 (vector 153) in internal loopback. There is no physical storm: storms are injected.
- **Drivers.** Only drivers written in this project. **No third-party driver** (PENDING).
- **Timing.** One board, one boot. The soak lasted 30 minutes, not hours. Interrupt assertion → kernel entry was not measured.
- **Not done.**
  - a real boot (L-70);
  - HAM (absent from the image);
  - power-loss durability (no rig): persistence is proven across restarts, missing records, corruption and a wiped directory only;
  - `secpol` / ability-restricted service.

## 3. Before production use (owner actions)

1. **Integrate one real driver** (`QNX_DRIVER_INTEGRATION.md` §F). Choose its fail policy (§D) in the device's safety case, then fault-inject on its hardware.
2. **Tune policy per device** from measured legitimate peak traffic. Confirm there is no quarantine at maximum legitimate load.
3. **Boot.** Add `irqf-boot.sh` to the image's start-up and test it with a controlled reboot. This needs approval.
4. **Storage.** Put the state directory on storage whose fsync latency is acceptable. Measure it with the bench (L-68: up to 231 ms on SD). Run a power-cut test if the latch must survive power loss.
5. **Supervise** `irqf-svcd`, with HAM where available. **Restrict privileges** (PATHSPACE only). Remove the fault-injection commands from production drivers.
6. **Second target.** Run `tests/run_all_validation.sh` on the product's QNX release and architecture.
7. **Longer runs.** Soak for hours with the product's real traffic.

## 4. Known limitations

The full list is in `docs/KNOWN_LIMITATIONS.md` (L-01 … L-72), and the task mapping is in `docs/HARDENING_CHECKLIST.md`. The most relevant:
- The service governs only drivers that integrate. It never masks a line it does not own.
- Hang detection is a lease on messages (L-57).
- There is one receive thread, and record fsyncs stall it (L-68).
- OBSERVED mode is advisory only.
- The ungoverned fail policy has no quarantine (L-69).
