# Evidence: real driver integration (API 2)

Branch `feature/qnx-native-independent`, captured on 2026-12-15 on a Raspberry Pi 4B running QNX 8.0.0, built natively with QNX clang 22.1.8 into a separate tree (`~/irqf-native/out`, clean `rm -rf out` before the final run). The deployed build-29 binaries in `/data/IRQ-Fence/bin` were **not** changed: their SHA-256 values are listed before and after the run (`state_before.txt`, `state_after.txt`) and equal `docs/BINARY_HASHES.md`. The target's address is not recorded here.

Labels in the files: **[SYNTHETIC]** software event source, no hardware interrupt · **[RHI]** real hardware interrupt (PL011 UART2, vector 153, internal loopback) · **[SFI]** synthetic fault injection on the real line · **[API] / [PROCESS]** protocol / process lifecycle.

| File | Content | Result |
|---|---|---|
| `build_framework.txt` | clean generic build, `-Wall -Wextra -Werror`, binary list, soname of `libirqf_client.so.2`, PL011-symbol check | rc=0, no warnings |
| `build_rpi4.txt` | optional Pi adapter build incl. `irqf-sample-driver-pl011(-test)` | rc=0 |
| `framework_validation.txt` | `run_framework_validation.sh`: strict ISO build (`-pedantic-errors -Wshadow -Werror`, no QNX headers) + portable suite, QNX build, `irqf-test-qnx`, host and service scenarios | 534/534, 534/534, 95/95 [SIM] |
| `platform_independence.txt` | `check_platform_independence.sh` | PLATFORM_INDEPENDENT |
| `rdi_run1.txt` … `rdi_run3.txt` | `irqf-test-rdi`: separate `irqf-svcd` and independent sample-driver processes, T01–T20, three consecutive runs | 3 × 160/160 [SYNTHETIC][API][PROCESS] |
| `rdi_run1_service_driver_logs.txt` | the service and driver logs of run 1 | — |
| `leak_check.txt` | one service instance, 30 driver lifetimes (20 SIGTERM, 10 SIGKILL): descriptor count and heap of `irqf-svcd` before/after, registrations left | 8 → 8 descriptors, heap unchanged, one DEAD registration kept by design (adoption) |
| `sample_driver_pl011_hw.txt` | the same sample driver with the PL011 backend owning vector 153: H0 refusals, H1 real RX interrupts reported 1:1, H2 EBUSY in both directions, H3 stuck-cause storm quarantined by the driver's own mask/IMSC and recovered through the real probe, H4 LATCHED across a service restart + operator recover, H5 crash → `DRIVER_CRASH`, line released, adoption | 29/29 [RHI][SFI] |
| `package_build.txt`, `package_install_test.txt` | `make_package.sh` (24 files, SHA256SUMS); install to a temporary prefix, build the sample from the package only (static and shared, `NEEDED libirqf_client.so.2` checked), start/stop scripts, duplicate start refused, `irqf-test-rdi` from the package | 14/14 |
| `rc2_test_core.txt` | RC2 unit suite, branch build | 395/395 |
| `host_pl011_hw.txt` | generic OWNED host on the PL011 (G0–G4) | as in `evidence/framework/` |
| `rc2_hw_extended.txt`, `rc2_regression.txt` | RC2 hardware regression (X1–X8; `regression_rc1.sh` all groups) with the branch binaries | equal to the earlier recorded run after normalising numbers; only differences: the two new sample-driver binaries in the hash list, and the ledger's A/B slot alternation |
| `sdk_headers.txt` | the SDK declarations and macro values API 2 and the sample driver rely on (`ConnectClientInfo`, `struct _client_info`, `MsgRegisterEvent`, interrupt flags, resource-manager calls) | QNX 8.0.0 headers |
| `state_before.txt`, `state_after.txt`, `state_diff.txt` | interrupt owners (0x99 and console 0x7d), names, driver paths, shm, temp dirs, processes, deployed binary hashes | no change except shm: two objects left by an earlier iteration of the hardware script (`irqf.hwsd*`, this work's own name) — the final script removes them; 0 left after its re-run |
| `dev_rdi_first_run.txt` | development record: the first run of `irqf-test-rdi` (144/155) | kept as recorded |
| `dev_sample_driver_pl011_hw_first_run.txt` | development record: the first complete hardware run (24/27) | kept as recorded |

Findings from the development runs, all fixed before the final run:
- T05/T06: the test expected admission to *drop* events; admission defers them (the line stays masked while an event is held), and the held event's kernel mask makes a second MASK unnecessary. The assertions were corrected to what the design guarantees (no more passes than the token budget; SOURCE_OFF executed).
- T12: an idle driver using notification did not notice a service restart. The sample driver now checks the service every 200 ms.
- T15: a driver that falls back to polling could not be quarantined with the default hold window (L-51). The sample driver widens the hold window when polling.
- T19: the test tried to make MASK fail on a line that was already masked. It now uses a driver-reported storm on an unmasked line, plus a SOURCE_OFF failure during a bucket storm.
- Hardware script: `svc` (a shell function) was called inside `sh -c`. Fixed; the H5 crash entry was there all along.
- `crash-in-service` could, in principle, report a pass before SIGKILL was delivered; the driver now never returns from the injection.

H5 note: the injected crash happens in the next granted SERVICE pass; in the final run that was a 50 ms sentinel pass (`events=0 passes=4`), which is a SERVICE directive like any other — the service counted it as device evidence (`crashes=1`).
