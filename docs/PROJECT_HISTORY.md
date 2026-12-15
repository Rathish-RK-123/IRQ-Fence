<!-- The project README as it stood before the public release (2026-12-15), kept unchanged as history. The current overview is ../README.md. -->

# IRQ-Fence (QNX OS 8.0, Raspberry Pi 4)

Interrupt-storm containment and persistent fault diagnosis for a QNX driver:
- a token-bucket rate bound on service passes;
- a quarantine, probe and latch state machine;
- a CRC-protected latch record (shm + durable mirror);
- seqlock telemetry;
- an evidence-gated respawn guard;
- per-CPU load admission arithmetic.

The spec is `docs/IRQ-Fence final architectural proposal for QNX OS 8.0.pdf`.

## Final release (RC2 build 29 + terminal-demo addendum)
- **Start here:** `SUBMISSION_README.md` (file index) and `docs/FINAL_SUBMISSION_REPORT.md` (acceptance table).
- **Architecture:** `docs/ARCHITECTURE_DIAGRAM.svg` and `docs/ARCHITECTURE_OVERVIEW.md`.
- **Run the demo on the target:** `cd ~/irqf && sh tools/irqf-demo.sh` (`docs/TERMINAL_DEMO_GUIDE.md`).
- **Scope, stated plainly:**
  - target **QNX 8.0.0** on a Raspberry Pi 4B (8.0.5 not validated);
  - UART testing used PL011 UART2 in **internal loopback** only (no external UART validation);
  - storms are **synthetic fault injection** (real interrupts from a deliberately uncleared source);
  - the PTY bridge is **not a native io-char driver**;
  - no HAM integration;
  - no kernel interrupt-entry latency measurement;
  - no controlled reboot-persistence test.
- **Limitations:** `docs/KNOWN_LIMITATIONS.md`.

The status notes below are the project's history, kept unchanged in substance.

> **Status RC1 (2026-12-15, build 25):** built natively on the Pi (QNX **8.0.0**; 8.0.5 not available, so not claimed). The full RC1 regression passes on the hardware (`evidence/rc1/FINAL_regression_rc1_build25.txt`):
> - 270/270 target tests; seqlock and SPSC ring stress tests clean on 4 cores;
> - storm contained in 6.41–6.44 ms, also under 4-core CPU load; defect D13 (the sporadic-scheduling default starved containment) was found and fixed;
> - `/dev/ser9` client data path (a raw resource manager, not io-char);
> - guard hang detection through a heartbeat;
> - driver and ledger run as uid 1000 after setup;
> - timing analysis based on measured values.
>
> New docs: `docs/SOURCE_CODE_AUDIT.md`, `REAL_TIME_ANALYSIS.md`, `SUPERVISION_AND_RECOVERY.md`, `FINAL_ENVIRONMENT_ASSESSMENT.md`, `PROJECT_RECOVERY_AND_BASELINE.md`. The 15 acceptance answers are at the end of `docs/FINAL_ENGINEERING_REPORT.md`. HAM is blocked (not on the image).
>
> **Earlier status (2026-12-14), kept for history:** compiled natively on the Pi (QNX 8.0.0, QNX clang 22.1.8, `-Werror`), deployed to `/data/IRQ-Fence`, and verified on the BCM2711. Results:
> - 157/157 target tests (build 22);
> - real PL011 interrupts on vector 153;
> - a synthetic interrupt storm contained in 6.4–7.0 ms and latched after 5 strikes;
> - the latch survives a restart, and a corrupt record fails safe;
> - guard crash classification works;
> - after an unplanned power loss, every copy survived and latched lines came back LATCHED. This was one uncontrolled observation, not a controlled reboot test, so reboot persistence is not claimed (E10);
> - the post-recovery C11 / lifecycle audit fixed 5 defects;
> - the ledger resource manager `irqf-ledgerd` is implemented and tested.
>
> See `docs/RECOVERY_REPORT.md`, `docs/FINAL_ENGINEERING_REPORT.md` and `docs/TEST_RESULTS.md`. Raw output is in `evidence/`.

## Layout

| Dir | Content |
|---|---|
| `core/` | Token bucket, state machine (portable C11, no OS calls) |
| `uart/` | PL011 HAL with BCM2711 quirks |
| `qnx/` | `devc-irqf` driver main, `irqf-ledgerd` ledger resource manager |
| `guard/` | `irqf-guard` respawn supervisor |
| `ledger/` | Admission arithmetic, ledger text protocol |
| `telemetry/` | Latch record, CRC, disk mirror, seqlock telemetry |
| `tests/` | `test_core.c` (C suite, runs on QNX), `model/irqf_model.py` (reference model) |
| `tools/` | `pl011_peek.c`: read-only in-block register dump; `irqf_timing.c`: timer characterisation (reads ClockPeriod only) |
| `tests/hw/` | `regression_rc1.sh`: full on-target RC1 regression |
| `build/` | `build_native.sh`, `rebuild_deploy_native.sh` (on-target build), `recon_pi.sh` (read-only), plus cross-build scripts (`build_qnx.ps1`, `Makefile.qnx`; need SDP) |
| `evidence/` | Raw, unedited outputs |
| `docs/` | Analysis, architecture, guides, traceability, results, limitations |

## Quick start
- **Pi:** `ssh -i ~/.ssh/irqfence_qnx -m hmac-sha2-512 qnxuser@<PI_ADDRESS>` (address kept in `build/pi_target.conf` as `IRQF_PI_HOST`; DHCP, may change)
- **Build, test and deploy on the Pi:** `cd ~/irqf && sh build/rebuild_deploy_native.sh`
- **Run (loopback):** `sudo -n /data/IRQ-Fence/bin/devc-irqf -b fe201400 -i 153 -L -g 8 -d 10`
- **Model:** `python -I tests/model/irqf_model.py`

Start reading at `docs/FINAL_ENGINEERING_REPORT.md`, then `docs/HARDWARE_ADAPTATION.md` and `docs/DEPLOYMENT_GUIDE.md`.
