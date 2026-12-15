# Validation matrix (framework branch)

Target: Raspberry Pi 4B, **QNX 8.0.0**, QNX clang 22.1.8 (native), 2026-12-15. Evidence: `evidence/framework/` and, for the real-driver integration (API 2), `evidence/driver_integration/` (index in each README).

**Classes.**
- **SIM:** simulated interrupt events. The mock device runs on a synthetic line, through real QNX pulses, timers, scheduling, message passing and shared memory.
- **HW:** a real hardware interrupt (PL011 UART2, vector 153, internal loopback).
- **SFI:** synthetic fault injection on real hardware.

A SIM result proves the governance logic and the QNX mechanisms. **It does not validate any hardware interrupt path.**

## 1. Suites

| Suite | Command | Class | Result |
|---|---|---|---|
| Portable framework tests (strict ISO C11, no QNX headers) | `sh build/build_portable.sh` | SIM (pure logic) | **534 passed, 0 failed** (API 2; 448 at commit 0970952) |
| Same sources, QNX build | `out/fw/irqf-test-fw` | SIM | **534 passed, 0 failed** |
| Real-driver integration (separate `irqf-svcd` + independent sample-driver processes, T01–T20) | `sudo out/fw/irqf-test-rdi -b out/fw` | SIM (synthetic event source) + API + PROCESS | **160 passed, 0 failed** |
| Sample driver owning the real PL011 line | `sh adapters/rpi4_pl011/tests/hw/sample_driver_pl011_hw.sh` | HW + SFI | **all H0–H5 checks pass** (`evidence/driver_integration/`) |
| Deployment package (install, build from it, start, test, stop) | `sh tests/qnx/package_install_test.sh` | SIM | **all P1–P6 checks pass** |
| QNX integration suite | `sudo out/fw/irqf-test-qnx` | SIM on real QNX APIs | **95 passed, 0 failed** (final sources: 1 run in the validation script + 5 repeats, all 95/95; `qnx_suite_repeat.txt`) |
| RC2 unit suite, branch build | `out/rpi4/irqf-test-core` | logic + PL011 HAL | **395 passed, 0 failed** |
| RC2 hardware regression, branch binaries | `IRQF_BIN=out/rpi4 sh adapters/rpi4_pl011/tests/hw/regression_rc1.sh` | HW + SFI | all groups (T1, R1–R3, S1, S1L, S2–S4, H1, H2, I2, U1, C1, V1, TM) give the RC2 results; exit 0 |
| Generic host on the PL011 | `sh adapters/rpi4_pl011/tests/hw/host_pl011_hw.sh` | HW + SFI | G0–G4 as expected; exit 0 |
| Framework end-to-end (no hardware) | `sh tests/qnx/run_framework_validation.sh` | SIM | B1–B2, T1–T3, H1–H6, D1 as expected |
| Platform independence | `sh tests/check_platform_independence.sh` | static + `nm` | `PLATFORM_INDEPENDENT` |

## 2. Required test areas

| Area | Tests | Class | Result |
|---|---|---|---|
| Portable unit tests | `test_framework.c`: all 18 groups | SIM | pass |
| QNX API integration | `test_qnx_fw.c`: compat probe, `name_attach`/`name_open`, `MsgSendv`, `MsgRegisterEvent`/`MsgDeliverEvent`, disconnect pulses, timers; `irqf-caps` | SIM | pass |
| Mock driver | `irqf_mock_driver.c` in `t_normal_traffic`, `t_storm_*`, `t_concurrency`; `irqf-mockdrv` in D1 | SIM | pass |
| Synthetic events | mock device (raise, storm, heal, probe fail) on the synthetic line: `test_gov_*`, H1–H6 | SIM | pass |
| Service accounting / budget | `test_reg_accounting` (events, passes, `svc_ns_max`, `over_cost`), `test_reg_cpu_budget`, `t_cpu_budget`, D1 `budget0` | SIM | pass |
| Fault containment | `test_gov_storm_latches`, `test_gov_contain_latency_episode`, `test_reg_storm_containment`, `t_storm_latch`; HW: G2 (3 trials) and RC2 S1/S1L | SIM + SFI on HW | pass. HW containment 6.28–6.93 ms after the first refused interrupt (2 runs × 3 trials × 5 episodes) |
| Registration | `test_reg_ownership_and_lifecycle` (NOSPC, EXIST, stale handles, adoption), `t_ownership_child` (PERM from another process) | SIM | pass |
| Recovery | `test_gov_storm_heals`, `test_reg_heal_and_no_probe_cap`, operator recover/quarantine, `t_storm_heal_and_poll`, H3 SIGHUP reset, HW G3 | SIM + HW | pass |
| Capability negotiation | `test_reg_negotiation`, `t_negotiation` (unknown bits, unoffered scaps, OWNED refused, degrade to OBSERVED, OBSERVED + enforcement refused) | SIM | pass |
| Concurrency | `t_concurrency`: 8 drivers × 250 Hz on one shared connection + 1 storming neighbour in parallel threads; D1 16 registrations in 16 threads; RC2 seqlock/ring stress | SIM | pass: 8/8 clean, neighbour LATCHED |
| Unsupported capability | `t_unavailable` (no service → `IRQF_E_UNAVAIL`); service without NOTIFY/CPU_BUDGET → `IRQF_E_NOTSUP`; `irqf-caps -r owned` as qnxuser → NOT MET, exit 1; `irqf-svcd` refuses policy keys | SIM | pass |
| Persistence / fail-safe | `test_reg_persistence_failsafe`, `t_persistence` (record file 32 B, corrupt → LATCHED reason 6), H2 restart LATCHED | SIM | pass |
| Crash evidence | `test_reg_owner_death`, `t_death_evidence` (3 driver processes die in SERVICE → LATCHED), H6 (unchanged guard + host), RC2 S3/H1/H2 | SIM + SFI | pass |
| Interrupt ownership | HW G4: generic host refused (EBUSY) while `devc-irqf` owns vector 153, and the reverse; OWNED registration refused by the service | HW | pass |
| New device without core change | `test_gov_new_device_module` (a device module written in the test, not in the core) | SIM | pass |
| Independent driver process (API 2) | `irqf-test-rdi` T01–T16: registration, negotiation, events, service time, budget, quarantine delivery and execution, recovery, crash/disconnect, multiple and concurrent drivers, service restart, invalid and unauthorized requests (3 uids), NOTIFY refused → polling, clean shutdown | SIM + PROCESS | pass |
| Liveness and fault classification (API 2) | `test_reg_api2_*`; `irqf-test-rdi` T17 heartbeat/hang, T18 service timeout, T19 directive failure → LATCHED, T20 driver storm vs device fault vs bucket storm | SIM + PROCESS | pass |
| Driver-owned real interrupt | `sample_driver_pl011_hw.sh` H1 (events 1:1), H2 (EBUSY both directions), H3 (stuck cause quarantined by the driver's own mask, recovery through the real probe), H4 (LATCHED across a service restart), H5 (crash → `DRIVER_CRASH`, line released) | HW + SFI | pass |

## 3. Acceptance criteria

| # | Criterion | Evidence | Met |
|---|---|---|---|
| 1 | Generic framework has no Pi/PL011/BCM dependency | `platform_independence_check.txt` | yes |
| 2 | Core builds independently | `build_portable.sh`: ISO C11, `-pedantic-errors`, no `_QNX_SOURCE` | yes |
| 3 | QNX layer builds against the verified SDK | `build_framework.sh`, `-Werror`, QNX 8.0.0 | yes |
| 4 | Runs with mock drivers | `irqf-test-qnx`, `run_framework_validation.sh` | yes (SIM) |
| 5 | Registration and accounting work | section 2 | yes (SIM) |
| 6 | Unsupported capabilities fail safely | section 2 | yes |
| 7 | Pi preserved as an optional adapter | `adapters/rpi4_pl011`, HW runs | yes |
| 8 | Regression preserved | 395/395, RC2 hardware regression with branch binaries | yes |
| 9 | Compatibility documented accurately | `SUPPORTED_QNX_VERSIONS.md`, `QNX_API_COMPATIBILITY.md` | yes |
| 10 | Hardware operations isolated | `irqf_dev_ops_t`, `irqf_line_ops_t`, audit | yes |
| 11 | A new device needs no core change | `test_gov_new_device_module`; integration guide | yes (SIM; no second real device was available) |
| 12 | No universal-compatibility claim | `SUPPORTED_QNX_VERSIONS.md` | yes |

## 4. Not validated

- **Any real device other than the Pi's PL011**, and any external interrupt source. All storms are synthetic.
- **A real third-party QNX driver** integrating through `irqf-svcd`. Only drivers written in this project did: the mock driver and the independent sample driver (which owned the real PL011 line on the Pi).
- **Hang detection beyond the heartbeat lease**: arbitrary kernel or driver hangs are not detected.
- **Boot-time start in the real boot sequence** (the boot entry point and the install/upgrade/rollback lifecycle were tested by hand, `test_lifecycle.sh`; no boot configuration was changed).
- **QNX releases other than 8.0.0; other BSPs.** x86_64 only *compiles* (with the same ABI layout); it was never linked or run.
- **Device assertion → kernel entry latency** (needs an external instrument). Kernel delivery → driver → done was measured from the kernel trace (hardening pass).
- **Reboot / power-cut persistence** of the per-registration records. No controlled test was run, same as RC2. Restart, missing-record, corrupt-record, lost-index and wiped-directory recovery were tested (`test_persistence.sh`).
- **The SDP cross-build route** (no SDP available).
- **Hours-long soak.** The longest run is a 30-minute soak (8 drivers, 187 storms, 62 driver crashes, 18 service kills, no leak).

## 5. Hardening pass (2026-12-15): master validation

`sh tests/run_all_validation.sh` runs everything below on the target and writes `report.tsv` and `report.json`, with one PASS, FAIL, BLOCKED or NOT_TESTED per item. It exits 1 if any required item does not pass. The final run is in `evidence/hardening/validation/`.

| ID | Item | Class | Required |
|---|---|---|---|
| E1–E4 | platform, sudo, branch/tree (git on the host), manifest | — | E1, E2 |
| B1–B6 | portable build, framework build (-Werror), platform independence, package, PL011 adapter build, x86_64 compile-only + ABI | build | B1–B5 |
| T1 | `irqf-test-fw` | SIM | yes |
| T2 | `irqf-test-qnx` | SIM on QNX APIs | yes |
| T3 | `irqf-test-rdi` T01–T26 | SIM + PROCESS | yes |
| T4 | `test_persistence.sh` P01–P13 | SIM + PROCESS + storage | yes |
| T5 | `test_lifecycle.sh` L0–L10 | deployment | yes |
| T6 | `package_install_test.sh` | deployment | yes |
| T7 | `tools/security_scan.sh` (host, needs git) | static | on the host |
| P1 | `bench_run.sh` | measurement | optional |
| S1 | `soak.sh N` | endurance | optional |
| H1–H3 | PL011 hardware: generic host, sample driver, kernel-trace latency | HW | optional; runs only on a Pi 4 with vector 153 free |
| X1–X7 | real boot, power loss, HAM, third-party driver, other QNX releases/SDP, x86_64 run, interrupt-entry latency | — | always reported BLOCKED |