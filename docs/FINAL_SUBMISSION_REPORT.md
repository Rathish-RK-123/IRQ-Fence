# IRQ-Fence: final verification and submission report

**Release:** RC2 build 29 (binaries unchanged) plus the terminal-demo addendum: `tools/irqf-demo.sh`, and the helpers `irqf-tele` and `irqf-sigdfl`.

**Binaries:**
- The offline submission package contains them in `bin/` and `bin/demo-addendum/`.
- The public GitHub repository is **source-only**: QNX's redistribution terms could not be confirmed. Expected hashes are in `docs/BINARY_HASHES.md`, and a rebuild reproduces them byte-identically.

**Date:** 2026-12-15.

**Evidence:** `evidence/demo/final/` (index: its `README.md`). Paths in this report are relative to the submission root.

**Pi timestamps:**
- Files F01–F04 and D01–D11 were captured while the Pi had no valid clock, so their Pi timestamps show 1970 (boot-relative).
- R01, R02 and R03 were captured after the Pi had restarted by itself; they show real UTC (Dec 15 2026).

**Pi address:** written as `<PI_ADDRESS>` throughout. Set your own address in `build/pi_target.conf`.

## Scope statements
- **Target:** Raspberry Pi 4B (BCM2711, 4 × Cortex-A72) running **QNX 8.0.0** (`uname`: `QNX qnxpi 8.0.0 2026/06/05-16:21:14EDT RaspberryPi4B aarch64le`). QNX 8.0.5 is not installed and is not validated.
- **UART:** all UART testing used PL011 UART2 in **internal loopback** (CR.LBE). No external UART was validated.
- **Faults:** storms and crashes are **synthetic fault injection**. The test build leaves interrupt causes uncleared, so the hardware raises real interrupts; crashes come from `-K`. None is a physical fault.
- **Client path:** the PTY bridge (`-P`, via devc-pty) is **not a native io-char driver**: no io-char library or headers are on the image. `/dev/ser9` is a raw resource manager.
- **Not claimed:**
  - **Controlled reboot persistence.** The latch survives driver restarts and loss of shared memory. The Pi restarted on its own several times (power losses); none of these was a controlled test, and none is used as a claim.
  - **Kernel interrupt-entry latency.** Containment times (about 6.3 ms) are measured in user space from the driver's receipt of the first interrupt pulse.
  - **HAM integration:** HAM is not on the image.

## 1. Integrity verification

| Check | Result | Evidence |
|---|---|---|
| RC2 zip sha256 = released value `5328f9d3…625ba` (Windows and Pi) | PASS | F03, F02, R01 |
| RC2 MANIFEST 222/222 (Windows folder, zip extract, Pi folder) | PASS | F03, F02, R01 |
| RC1 unchanged: zip `41267917…d406`, MANIFEST 167/167 | PASS | F03, F02, R01 |
| **Source → binary:** all 9 build-29 binaries rebuilt from the Pi source with the build-29 commands are byte-identical to the deployed binaries (rebuilt into `/tmp`; nothing deployed) | PASS 9/9, twice (before and after the Pi restart) | F02, R01 |
| Deployed binaries = RC2 package `bin/` = this submission's `bin/` | PASS, 0 differences | F02, F03, R01 |
| Windows source = Pi source (`~/irqf`, 57 files) | PASS 57/57 | F03 |
| Demo helpers (`bin/demo-addendum/` in the submission package) = build log B2 = copies on the Pi | PASS (`irqf-tele` 35fa3638…, `irqf-sigdfl` c5bc3e06…) | `evidence/demo/B2_build_demo_tools_with_sigdfl.txt` |
| Terminal launcher: all menu options plus error cases | PASS 26/26 | F04 |
| Resources afterwards: vector 153 free; console 0x7d attached; no IRQ-Fence processes or irqf shm | PASS | F02, D11, R01, R02, R03 |

**Failed initial attempts (kept, clearly labelled):**
- **F01:** integrity script looked for package manifests in the wrong folder; fixed and re-run as F02.
- **`evidence/demo/` T05, V1 and V2:** launcher bugs and finding L-50, all fixed before V3, F04, D01–D11, R01 and R02.

## 2. Acceptance table

| # | Requirement | Implementation status | Actual test result | Evidence | Remaining limitation |
|---|---|---|---|---|---|
| 1 | Bounded interrupt service (token bucket) | Implemented (`core/irqf_bucket.c`; τ = 250 µs, B = 4) | During the storm: 29 passes per 200 ms against a bound of 804; 40 holds; timeline `tokens=0 → DEFERRED → T tokens=1` | D06, D03 | Live token count only in the driver's event timeline, not in telemetry |
| 2 | Storm detection and quarantine | Implemented (`core/irqf_fsm.c`, `qnx/irqf_drv.c`) | 5 episodes contained 6.35–7.27 ms after the first interrupt; strikes 1→5; u1_viol 0. Re-check after restart: 6.348 ms, LATCHED | D05, D06, R02 | Synthetic only; user-space timing |
| 3 | Fault latching with a persistent record | Implemented (2-copy CRC-16 shm record + fsync'd disk mirror) | LATCHED at strike 5; record `latched=1 reason=1(defer-limit) strikes=5`; UART IMSC = 0 | D05, D09 | No controlled reboot test |
| 4 | Latch survives a driver restart; operator RESET | Implemented | Restarted with only the disk record → `-> LATCHED`; SIGHUP → `PROBING → ARMED` | D08, R02 | Build-29 driver loses RESET if started with SIGHUP ignored (L-50). The demo avoids it with `irqf-sigdfl`; the driver fix is for the next release |
| 5 | Corrupt record fails safe | Implemented | S4 `corrupt record -> LATCHED` ok | D10, R02, R03 | — |
| 6 | Crash evidence (guard) | Implemented (`guard/irqf_guard.c`) | 3 synthetic SIGSEGVs in SERVICE → `crashes = 3 -> LATCHED`, IMSC 0 | D08, R02 | Crashes are synthetic |
| 7 | Guard supervision | Implemented (`supervisor/`) | Guard SIGKILLed → orphaned driver stopped → `start #2` → `final state=STOPPED … rc=0` | D08, R02 | The supervisor itself is unsupervised (no HAM, L-41) |
| 8 | Normal UART operation | Implemented (`uart/pl011.c`) | Generator rx 3200 / tx 3232, 0 quarantines; 4096 B tty round trip identical | D04 | Internal loopback only |
| 9 | Client data path | `/dev/ser9` raw resmgr; PTY bridge `-P` | C1 bulk identical; PTY 4096 B identical | D10, D04 | **Not a native io-char driver** (L-40) |
| 10 | Telemetry | Implemented (104 B seqlock) | Live snapshots ARMED → QUARANTINED → LATCHED, with rates | D03, D06 | — |
| 11 | Startup and self-test | Implemented | supervisor → guard → driver RUNNING; loopback self-test 84.6 µs; vector 153 attached EXCLUSIVE | D02 | — |
| 12 | Unit tests on the target | 395 tests (`irqf-test-core`) | 395 passed, 0 failed (also after the restart) | D10, R02, R03 | — |
| 13 | Hardware regression | `tests/hw/regression_rc1.sh` | All 9 automatic checks ok (also after the restart) | D10, R02, R03 | — |
| 14 | Terminal demo launcher | `tools/irqf-demo.sh` (options 0–9) plus helpers `irqf-tele` / `irqf-sigdfl` (prebuilt in the submission package; built by `tools/build_demo_tools.sh`) | 26/26, including menu, BLOCKED paths, timeout, foreign owner untouched | F04, D01–D11 | Helpers must be installed in `/data/IRQ-Fence/demo/bin` on the target (`docs/TERMINAL_DEMO_GUIDE.md`) |
| 15 | No interference with the system | Process, interrupt and shm checks | Console 0x7d untouched; 0x99 free; no strays | D01, D11, F02, R01 | — |
| 16 | Source-to-binary reproducibility | `build/build_native.sh` | 9/9 byte-identical, twice | F02, R01 | Native on-target build only; SDP makefiles never run (L-47) |
| 17 | Kernel interrupt-entry latency | Not implemented | Not measured | — | No trace decoder on the image (L-45) |
| 18 | External UART / physical storm | Not done | Not tested | — | Needs pin-mux changes and wiring (approval) |
| 19 | HAM integration | Blocked | — | — | HAM not on the image |
| 20 | Controlled reboot persistence | Designed (disk mirror) | Not tested | — | No reboot was approved (L-36) |

All limitations are listed in `docs/KNOWN_LIMITATIONS.md` (L-01 … L-50).

## 3. Final demonstration run (D01–D11) and re-checks (R01–R03)

| Step | Option | Exit | Duration |
|---|---|---|---|
| QNX and Pi identification | — | 0 | <1 s |
| Startup | 1 | 0 | 4 s |
| Telemetry of the service | 4 | 0 | 5 s |
| UART loopback | 2 | 0 | 11 s |
| Synthetic storm | 3 | 0 | 6 s |
| Token bucket, live storm | 4 | 0 | 5 s |
| Detection and quarantine status | 5 | 0 | 1 s |
| Recovery and latching | 6 | 0 | 21 s |
| Persistent records | 7 | 0 | 3 s |
| Regression suites | 9 | 0 | 112 s |
| Exit and resource check | 0 | 0 | 1 s |
| **R01** integrity after the Pi restart | — | 0 | — |
| **R02** after the Pi restart: id, 3, 6, 9, 0 | — | all 0 | 5 / 19 / 111 / 1 s |
| **R03** final addendum: id, 9, 0 + cleanup | — | all 0 | 111 / 1 s |

## 4. Final verification addendum: R03 (2026-12-15, Pi UTC 08:23)
**Evidence:** `evidence/demo/final/R03_latest_pi_regression_2026-12-15.txt`.
- **How it was captured:** by Claude over SSH, using `tests/hw/final_demo_run.sh` with the steps `id`, `9` and `end`.
- **Source of the log:** the user-described terminal log ("Pasted text(3).txt") was not available on the workstation, so this is a fresh, separate capture of the same suite. No output was reconstructed.
- **Context:**
  - The Pi had restarted by itself before this run (BootTime `Dec 15 08:00:24 UTC 2026`); it was not rebooted by us.
  - This is **not a controlled reboot-persistence test**.

| Item | R03 result |
|---|---|
| Latest regression (option 9) | **PASS, exit 0**; `395 passed, 0 failed`; 9/9 automatic checks ok |
| Synthetic storms (3 trials) | LATCHED; contained 6.331 / 6.321 / 6.330 ms after the first interrupt pulse |
| Latch survives restart, RESET (S2) | ok |
| Guard: 3 crashes → LATCHED (S3); hang detection → LATCHED (H1); false-latch prevention (H2) | ok |
| Corrupt record → LATCHED (S4) | ok |
| Ledger admission as uid 1000, second driver refused (I2) | ok |
| UART data path (C1) | `BULK_IDENTICAL 2930 bytes` |
| Timer characterization | lateness mean 689–703 µs, max ≤ 987 µs |
| Latest demo option 0 | **exited cleanly** (`option 0 result: PASS (rc 0) clean`) |
| Vector ownership and process cleanup | 0x99 owners 0; console 0x7d attached and untouched; 0 stray test processes; 0 IRQ-Fence processes; 0 irqf shm objects |

## 5. Starting the recorded demonstration
In PowerShell, using the address in `build/pi_target.conf`:
```
ssh -t -i $HOME\.ssh\irqfence_qnx -o IdentitiesOnly=yes -o MACs=hmac-sha2-512 qnxuser@<PI_ADDRESS>
```
Then on the Pi:
```
cd ~/irqf && sh tools/irqf-demo.sh
```
