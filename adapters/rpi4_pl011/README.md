# Raspberry Pi 4 / BCM2711 / PL011 reference adapter (optional)

This directory holds **all** hardware-specific code of IRQ-Fence. The generic framework (`core/`, `fw/`, `include/`) does not use any of it, and `tests/check_platform_independence.sh` verifies that. Use this adapter only on a Raspberry Pi 4 whose PL011 UART2 (`0xfe201400`, vector 153) is not owned by another driver.

| Path | What |
|---|---|
| `pl011.c`, `pl011.h` | PL011 HAL: bounded service pass, quiesce, probe, divisor, loopback (RC2 `uart/`) |
| `irqf_host_pl011.c` | **new:** the generic QNX host (`fw/qnx/irqf_host.c`) with a PL011 `irqf_dev_ops_t` module. `-b base -i vector` are required; no defaults; UART0 refused |
| `irqf_drv.c`, `irqf_dev.c`, `irqf_dev.h`, `irqf_pty.c` | the RC2 driver `devc-irqf` with `/dev/ser9` and the PTY bridge: logic unchanged, include paths adjusted (RC2 `qnx/`) |
| `tools/pl011_peek.c`, `tools/pl011_clkprobe.c` | register peek and clock probe (RC2 `tools/`) |
| `demo/` | RC2 terminal demo (`irqf-demo.sh`, `build_demo_tools.sh`) |
| `tests/hw/` | RC2 hardware regression and RC2 scripts (`IRQF_BIN` selects the binaries; default `/data/IRQ-Fence/bin`), plus `host_pl011_hw.sh` for the generic host |
| `build/build_rpi4.sh` | builds everything here into `out/rpi4` (never deploys) |
| `build/build_rpi4_legacy.sh` | the RC2 `build/build_native.sh` with the new source paths |
| `build/rebuild_deploy_native.sh`, `deploy.ps1`, `build_qnx.ps1`, `Makefile.qnx`, `pi_target.conf`, `recon_pi.sh` | RC2 deployment and cross-build files (the cross-build was never run: L-47). **`rebuild_deploy_native.sh` overwrites `/data/IRQ-Fence/bin`**; run it only to make a deliberate new release |

## Build and test (on the Pi, from the source root)

```sh
sh build/build_framework.sh                      # generic libraries first
sh adapters/rpi4_pl011/build/build_rpi4.sh       # -> out/rpi4
out/rpi4/irqf-test-core                          # RC2 unit tests (395)
IRQF_BIN=$PWD/out/rpi4 sh adapters/rpi4_pl011/tests/hw/regression_rc1.sh
sh adapters/rpi4_pl011/tests/hw/host_pl011_hw.sh # the generic host on the PL011
```

All hardware tests use the **internal loopback** (`UARTCR.LBE`). Storms are **synthetic**: the test build enables the TX interrupt and never clears it. Results on the branch: `evidence/framework/regression_rc2_with_branch_binaries.txt` and `evidence/framework/host_pl011_hw.txt`.

## Reproducing build 29

The RC2 binaries (`docs/BINARY_HASHES.md`) are reproducible byte-for-byte only from the RC2 tree, branch `main` at commit `cec887c`. On this branch the sources have moved and `core/irqf_fsm.c` gained two functions. clang embeds source paths and MD5s in the debug information, so every rebuilt binary has a different hash. The behaviour is the same: the complete RC2 regression passes with the branch binaries.
