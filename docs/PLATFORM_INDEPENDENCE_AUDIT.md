# Platform-independence audit

Scope: every source file of the RC2 tree (`main`, commit `cec887c`). For each, the question was: does it depend on the Raspberry Pi, BCM2711, PL011, GIC/ARM registers, a fixed address or vector, or a BSP? Mechanical check: `tests/check_platform_independence.sh` (result: `evidence/framework/platform_independence_check.txt`).

## 1. Findings in RC2

| File (RC2 path) | Hardware dependency found | Action |
|---|---|---|
| `uart/pl011.c`, `uart/pl011.h` | PL011 register map, BCM2711 0x200 block spacing, 48 MHz divisor, loopback bit | moved to `adapters/rpi4_pl011/` |
| `qnx/irqf_drv.c` | default base `0xfe201400`, vector 153, PL011 calls throughout the event loop, UART0 check, `mmap_device_memory` | moved to the adapter unchanged (RC2 driver kept as reference). Its device-independent event loop was re-implemented generically as `core/irqf_gov.c` + `fw/qnx/irqf_host.c` |
| `qnx/irqf_dev.c`, `irqf_dev.h`, `irqf_pty.c` | `/dev/ser9` UART client path and PTY bridge for the PL011 data path | moved to the adapter |
| `tools/pl011_peek.c`, `tools/pl011_clkprobe.c` | PL011 / BCM2711 register access | moved to the adapter |
| `tools/irqf-demo.sh`, `tools/build_demo_tools.sh` | drive `devc-irqf` on UART2 | moved to `adapters/rpi4_pl011/demo/` |
| `tests/hw/*.sh` | UART2, vector 153, `/data/IRQ-Fence/bin` | moved to `adapters/rpi4_pl011/tests/hw/`; binaries selectable with `IRQF_BIN` |
| `build/build_native.sh`, `rebuild_deploy_native.sh`, `deploy.ps1`, `build_qnx.ps1`, `Makefile.qnx`, `pi_target.conf`, `recon_pi.sh` | build or deploy the PL011 binary set to the Pi | moved to `adapters/rpi4_pl011/build/` |
| `uart/irqf_ring.c`, `irqf_ring.h` | none (SPSC ring, C11 atomics) | moved to `core/` |
| `core/irqf_bucket.c`, `irqf_fsm.c`, `irqf_stats.c` | none | kept; FSM gained `on_fault` / `on_recover` |
| `telemetry/irqf_record.c`, `irqf_tele.c` | none | kept |
| `telemetry/irqf_mirror.c`, `ledger/irqf_ledger_store.c` | none (POSIX files) | kept (QNX/POSIX tier) |
| `ledger/irqf_ledger.c`, `irqf_ledger_proto.c`, `supervisor/irqf_sup_fsm.c` | none | kept (portable tier) |
| `guard/irqf_guard.c`, `supervisor/irqf_supervisor.c` | none (POSIX spawn, shm phase byte). Comments mention `devc-irqf` | kept; they supervise any host that publishes the phase byte |
| `qnx/irqf_ledgerd.c` | none (resource manager) | kept in `qnx/` |
| `tools/irqf_tele_dump.c`, `irqf_sigdfl.c`, `irqf_timing.c` | none | kept |
| `tests/test_core.c` | tests the PL011 HAL among other things | kept; include paths point at the adapter (the RC2 unit suite deliberately stays complete: 395 tests) |

## 2. The framework after the change

| Tier | Files | Rule | Check |
|---|---|---|---|
| A portable core | `core/*`, `telemetry/irqf_record.*`, `telemetry/irqf_tele.*`, `ledger/irqf_ledger*.{c,h}` (except store), `supervisor/irqf_sup_fsm.c`, `adapters/mock/*`, `include/irqf/irqf_api.h`, `tests/test_framework.c` | ISO C11 headers only, `-std=c11 -pedantic-errors`, no `_QNX_SOURCE` | `build/build_portable.sh` (include allow-list, token check, compile) |
| B/C QNX layer | `fw/qnx/*`, `fw/client/*`, `fw/tools/*`, `telemetry/irqf_mirror.c`, `ledger/irqf_ledger_store.c`, `guard/`, `supervisor/irqf_supervisor.c`, `qnx/irqf_ledgerd.c`, `tools/` | documented QNX/POSIX interfaces only; no device memory, no fixed vector | `build/build_framework.sh` (nm: no `pl011_*`, no `mmap_device_memory`), `tests/check_platform_independence.sh` |
| D adapters | `adapters/mock` (generic, software only); `adapters/rpi4_pl011` (optional) | all hardware access lives here | built only by `adapters/rpi4_pl011/build/build_rpi4.sh` |

Result on the target, 2026-12-15:
- `PLATFORM_INDEPENDENT`: no hardware token in any code line of a generic source;
- no include of adapter code except the mock;
- no generic build script naming the Pi adapter;
- no PL011 or device-memory symbol in any of the 16 generic binaries and libraries.

Negative control: `irqf-host-pl011` contains 14 PL011 symbols, so the check detects a real dependency.

## 3. Hardware dependencies removed from the generic path

| Was | Now |
|---|---|
| fixed base address `0xfe201400` | no address anywhere in the generic code; the device module receives its own options (`irqf-host-pl011 -b`, no default) |
| fixed vector 153 | vector is a parameter of `irqf_qnx_line_attach()`; no default anywhere |
| PL011 service/quiesce/probe calls in the event loop | `irqf_dev_ops_t` (`service`, `source_off`, `source_on`, `probe`) |
| `InterruptMask/Unmask` hard-wired | `irqf_line_ops_t`: kernel line, synthetic line, or a test fake |
| `mmap_device_memory` + `ThreadCtl(IO)` in the core path | only in the device host that needs them (Pi adapter) |
| single-driver assumption | registry of up to 32 integrations per service; per-line hosts for owned lines |
| UART-specific telemetry (`rx_bytes`, `tx_bytes`) in the governor | device counters stay in the device module; the governor accounts events, passes, holds, service time and containment |

## 4. Residual references (documentation, not dependencies)

- **Comments** in generic files name the reference adapter as an example (e.g. `core/irqf_gov.h` lists `adapters/rpi4_pl011`). The checks exclude comment lines on purpose.
- **Default paths** `/data/IRQ-Fence/...` occur only in RC2 tools: the guard's usage text, the RC2 scripts, the demo. The generic binaries take every path as an argument.
- **Historical documents and evidence** (`docs/RC2_*`, `FINAL_*`, traceability files, `evidence/rc1`, `rc2`, `hw`, `demo`) keep the RC2 paths (`uart/`, `qnx/irqf_drv.c`, `tools/irqf-demo.sh`, `build/build_native.sh`, `tests/hw/`). They are records of what was tested at the time and are not rewritten. Use this mapping:

| RC2 path | Path on this branch |
|---|---|
| `uart/pl011.[ch]` | `adapters/rpi4_pl011/pl011.[ch]` |
| `uart/irqf_ring.[ch]` | `core/irqf_ring.[ch]` |
| `qnx/irqf_drv.c`, `irqf_dev.[ch]`, `irqf_pty.c` | `adapters/rpi4_pl011/` |
| `tools/pl011_peek.c`, `pl011_clkprobe.c` | `adapters/rpi4_pl011/tools/` |
| `tools/irqf-demo.sh`, `build_demo_tools.sh` | `adapters/rpi4_pl011/demo/` |
| `tests/hw/` | `adapters/rpi4_pl011/tests/hw/` |
| `build/build_native.sh` | `adapters/rpi4_pl011/build/build_rpi4_legacy.sh` |
| `build/rebuild_deploy_native.sh`, `deploy.ps1`, `build_qnx.ps1`, `Makefile.qnx`, `pi_target.conf`, `recon_pi.sh` | `adapters/rpi4_pl011/build/` |

## 5. What cannot be made hardware-independent

These belong to the driver or BSP by nature; `QNX_DRIVER_INTEGRATION.md` section C covers them:
- which interrupt vector a device uses;
- how a device's causes are disabled and cleared;
- what a valid probe or reset is;
- the bounded service routine itself.

IRQ-Fence governs these operations through `irqf_dev_ops_t` or through directives to the owning driver. It cannot perform them itself on unknown hardware, and it does not try.
