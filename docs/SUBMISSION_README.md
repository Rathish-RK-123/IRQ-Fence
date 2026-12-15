# IRQ-Fence: final submission

> **Framework branch note (feature/qnx-native-independent):** this document describes RC2 (build 29) as released on `main`. On this branch the Raspberry Pi/PL011 files moved to `adapters/rpi4_pl011/` (`uart/` → adapter, `qnx/irqf_drv.c` → adapter, `tests/hw/` → `adapters/rpi4_pl011/tests/hw/`, `tools/irqf-demo.sh` → `adapters/rpi4_pl011/demo/`, `build/build_native.sh` → `adapters/rpi4_pl011/build/build_rpi4_legacy.sh`). Full path map: `docs/PLATFORM_INDEPENDENCE_AUDIT.md` section 4. Build-29 binaries are byte-reproducible only from `main`.

IRQ-Fence contains interrupt storms in a QNX driver and keeps persistent fault records.
- **Release:** RC2 build 29, plus the terminal-demo addendum.
- **Target:** Raspberry Pi 4B, **QNX 8.0.0**.
- **UART:** PL011 UART2 in **internal loopback** only.
- **Faults:** synthetic fault injection.
- **PTY bridge:** not a native io-char driver.

Not claimed: QNX 8.0.5 validation, external UART validation, controlled reboot persistence, kernel interrupt-entry latency, native io-char, HAM integration.

| What | Where |
|---|---|
| Final report with the acceptance table | `docs/FINAL_SUBMISSION_REPORT.md` |
| Architecture diagram and explanation | `docs/ARCHITECTURE_DIAGRAM.svg`, `docs/ARCHITECTURE_OVERVIEW.md` (detail: `docs/ARCHITECTURE.md`) |
| Video demonstration guide (2 min 45 s) | `docs/VIDEO_DEMONSTRATION_GUIDE.md` |
| Terminal launcher and its guide | `tools/irqf-demo.sh`, `docs/TERMINAL_DEMO_GUIDE.md` |
| Demo helper programs | Source: `tools/irqf_tele_dump.c`, `tools/irqf_sigdfl.c`. Build script: `tools/build_demo_tools.sh`. Prebuilt: `bin/demo-addendum/` (submission package only) |
| Build instructions | `docs/BUILD_GUIDE.md`; `build/build_native.sh` (native on the target) |
| Deployment instructions | `docs/DEPLOYMENT_GUIDE.md`; `build/rebuild_deploy_native.sh`; target address in `build/pi_target.conf` (set `<PI_ADDRESS>`) |
| Source | `core/` `telemetry/` `uart/` `qnx/` `guard/` `ledger/` `supervisor/` `tools/` |
| Unit tests | `tests/test_core.c` (built as `irqf-test-core`); policy model `tests/model/irqf_model.py` |
| Hardware test scripts | `tests/hw/` (`regression_rc1.sh`, `rc2_*.sh`, `irqf_demo_validation.sh`, `final_integrity_check.sh`, `final_demo_run.sh`) |
| Final evidence | `evidence/demo/final/` (F01–F04, D01–D11, R01–R03; R03 = final verification addendum; see its `README.md`) |
| Earlier evidence | `evidence/demo`, `evidence/rc2`, `evidence/rc1`, `evidence/hw` and the other `evidence/` folders |
| Known limitations | `docs/KNOWN_LIMITATIONS.md` (L-01 … L-50) |
| Engineering reports | `docs/FINAL_SUBMISSION_REPORT.md` (final), `docs/RC2_ENGINEERING_REPORT.md`, `docs/FINAL_ENGINEERING_REPORT.md` (RC1-era, historical) |
| Build-29 binaries (AArch64 QNX; byte-identical to the deployed and RC2-packaged ones) | `bin/` (9 files) and `bin/demo-addendum/`. **Offline submission package only**; the public repository is source-only. Expected hashes: `docs/BINARY_HASHES.md` |
| Project history (the previous README) | `docs/PROJECT_HISTORY.md` |
| Licence | None granted yet (no LICENSE file) |
| Redactions made for public release | `REDACTIONS.md` |
| SHA-256 of every file | `MANIFEST.sha256` |

**Installing prebuilt demo helpers from the submission package** (from the public repository, build them with `sh tools/build_demo_tools.sh` instead) (only `/data/IRQ-Fence/demo/bin` is used; build-29 `bin/` is never touched):
```
mkdir -p /data/IRQ-Fence/demo/bin
cp bin/demo-addendum/irqf-tele bin/demo-addendum/irqf-sigdfl /data/IRQ-Fence/demo/bin/
chmod 755 /data/IRQ-Fence/demo/bin/*
```