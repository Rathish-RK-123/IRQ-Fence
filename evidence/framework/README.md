# Evidence: QNX-native, hardware-independent framework

Branch `feature/qnx-native-independent`, captured on 2026-12-15 on a Raspberry Pi 4B running QNX 8.0.0. Everything was built natively with QNX clang 22.1.8 into `~/irqf-native/out`, a separate tree. The deployed build-29 binaries in `/data/IRQ-Fence/bin` were **not** changed: their SHA-256 values were identical before and after all branch tests (`branch_binary_hashes.txt`). The target's address is not recorded here.

| File | Content | Class |
|---|---|---|
| `framework_validation.txt` | **final sources**, clean `out/`: `tests/qnx/run_framework_validation.sh`: portable build and audit, generic build, portable suite, capability checks, QNX integration suite, mock host scenarios H1–H6, service daemon with separate driver/operator processes (D1), cleanup | SIM: simulated interrupts only |
| `regression_rc2_with_branch_binaries.txt` | the complete RC2 hardware regression (`regression_rc1.sh`) run with the branch-built binaries via `IRQF_BIN`. The final clean rebuild produced byte-identical RC2 binaries (`branch_binary_hashes.txt`), so it applies to the final sources | HW + SFI (PL011 UART2, internal loopback) |
| `host_pl011_hw.txt` (final) | the generic host with the PL011 device module: refusals, exclusive attach, 3 synthetic-storm trials, latch persistence + SIGHUP reset, EBUSY ownership refusal in both directions | HW + SFI |
| `framework_validation_run1.txt`, `host_pl011_hw_run1.txt` | the same scripts one iteration earlier (portable suite then 447 checks; before the service refused policy keys). Kept as recorded | SIM / HW + SFI |
| `qnx_suite_repeat.txt` | `irqf-test-qnx` repeated 5 times on the final sources: 5 × 95/95, no leftover state, no stray process | SIM |
| `platform_independence_check.txt` | `tests/check_platform_independence.sh` + negative control | static, `nm` |
| `branch_binary_hashes.txt` | SHA-256 of every branch-built binary (not committed) and the unchanged build-29 check | - |

Not shown in these files: the development iterations that preceded them. The first compile had errors (type-name clashes, sign-compare). The first QNX suite run gave 92/95, and the three failures were real findings, all fixed:
- a test read only the first queued directive;
- a polling driver could never reach `k_defer` within the default window. This became an integration-contract rule (`hold_window ≥ k_defer × poll period`);
- the mock device replayed a stale backlog after a reset.

The validation also found and fixed:
- a containment-latency definition that counted admitted traffic before a storm;
- service policy keys that were accepted but ignored.
