# Supported QNX versions

## Verified

| QNX release | `_NTO_VERSION` | Target | Toolchain | What was run |
|---|---|---|---|---|
| **QNX 8.0.0** (`uname -r` 8.0.0, kernel build 2026/06/05) | 800 | Raspberry Pi 4B, AArch64 little-endian, 4 CPUs, 1 ms tick | QNX clang 22.1.8 shipped on the target image (native build) | full generic build with `-Werror`, portable suite, QNX integration suite, mock host and service scenarios, RC2 unit and hardware regression with the branch binaries, generic host on the PL011 |

That is the only release IRQ-Fence was compiled or run on. Evidence: `evidence/framework/`.

## Not verified, so not claimed

| Release | Status |
|---|---|
| QNX 8.0.x other than 8.0.0 (e.g. 8.0.5 SDP) | **not claimed.** The 8.0.5 SDP was never installed; the cross-build files (`adapters/rpi4_pl011/build/Makefile.qnx`, `build_qnx.ps1`) were never run (RC2 limitation L-47). |
| QNX 7.1, 7.0, 6.x | **not claimed.** The build refuses them (`_NTO_VERSION != 800`) unless `IRQF_ALLOW_UNVERIFIED_QNX` is defined. Known differences the framework already handles, all untested: without `_NTO_COF_REG_EVENTS` the notify event goes unregistered; without `_NTO_INTR_FLAGS_EXCLUSIVE` the OWNED path is refused. |
| x86_64 targets | **not claimed.** No x86_64 QNX target was available. Generic code makes no architecture assumption: no inline assembly, no register access, fixed-width types, C11 atomics. |
| Other boards / BSPs | **not claimed.** The generic framework touches no BSP-specific interface. A real device on another board needs its own device module or driver integration, and its own validation. |

## Porting checklist for another release

1. Build with `-DIRQF_ALLOW_UNVERIFIED_QNX` and read the compile-time line of `irqf-caps`.
2. Run `sh tests/qnx/run_framework_validation.sh`. It needs no hardware, and every check must pass.
3. Run `irqf-caps -r owned|synth|service` as the user each component will run as.
4. Validate your device module or driver integration on the real hardware, with its own fault-injection plan.
5. Then, and only then, add the release to the "Verified" table, with evidence.

The portable core (`build/build_portable.sh`) does not depend on any QNX release. It needs a C11 compiler with `<stdatomic.h>`. It was compiled only with QNX clang 22.1.8, in strict ISO mode without `_QNX_SOURCE`.

## Compatibility matrix (hardening pass, 2026-12-15)

Columns:
- **Compiles**: every generic source compiles with `-Werror`.
- **Links**: executables and libraries link.
- **Runs**: the validation suites run.
- **Interrupt integration tested**: a real interrupt is governed through the service.
- **Hardware validated**: a real device has been validated.

| Platform | Compiles | Links | Runs | Interrupt integration tested | Hardware validated | Evidence |
|---|---|---|---|---|---|---|
| QNX 8.0.0, AArch64 LE (Raspberry Pi 4B), native QNX clang 22.1.8 | **yes** | **yes** | **yes**: all suites pass (`tests/run_all_validation.sh`) | **yes**: the sample driver owns the PL011 UART2 line (vector 153) and is governed by `irqf-svcd`. The kernel-trace latency was measured | **PL011 in internal loopback only**: no external wiring, no physical storm | `evidence/hardening/` |
| QNX 8.0.0, x86_64 (`x86_64-pc-qnx8.0.0`), same compiler and installed headers | **yes**: 25/25 sources, and the API/wire structures have the AArch64 layout (56 static assertions) | NOT TESTED: no x86_64 libraries | BLOCKED: no x86_64 target | BLOCKED | BLOCKED | `cross_compile.txt` (`tests/check_cross_compile.sh`) |
| QNX 8.0.0, 32-bit x86 (`i386-pc-qnx8.0.0`) | **no**: the installed QNX 8.0 headers reject the target ("Endian not defined") | — | — | — | — | QNX 8.0 has no 32-bit targets |
| QNX 8.0.0, ARMv7 | BLOCKED: the compiler on the image has no ARMv7 QNX target | — | — | — | — | — |
| QNX 8.0.x SDP cross-build (`qcc`) | BLOCKED: no SDP available | BLOCKED | BLOCKED | BLOCKED | BLOCKED | L-22, L-64 |
| QNX 8.0.5 | BLOCKED: not installed. The compile-time version guard (`_NTO_VERSION == 800`) is kept. Which `_NTO_VERSION` an 8.0.5 SDP reports was not verified, and neither was its behaviour | BLOCKED | BLOCKED | BLOCKED | BLOCKED | — |
| QNX 7.1 / 7.0 | BLOCKED: refused at compile time unless `IRQF_ALLOW_UNVERIFIED_QNX` is set. Feature detection (`irqf_qnx_compat`) handles a missing `_NTO_COF_REG_EVENTS` and `_NTO_INTR_FLAGS_EXCLUSIVE`, but this is untested | BLOCKED | BLOCKED | BLOCKED | BLOCKED | — |

"Compiles" never implies "works". Until a row shows **yes** under Runs and Interrupt integration, IRQ-Fence is not supported on that platform.

**Portability audit**
The generic sources (62 files under `core`, `telemetry`, `ledger`, `supervisor`, `fw`, `include`, `guard`, `examples`, `adapters/mock`, `tools`, `qnx`) were checked for constructs that break on other targets:

| Check | Result |
|---|---|
| Pointer-to-integer casts | none |
| Packed structures (`#pragma pack`) | none |
| Inline assembly | none |
| Atomics | all C11 `<stdatomic.h>`. Their lock-freedom is *checked at compile time* (`ATOMIC_INT_LOCK_FREE`, `ATOMIC_LLONG_LOCK_FREE`), so a target without lock-free 64-bit atomics fails the build instead of running incorrectly |
| Byte layout | the RC2 ledger store uses an explicit little-endian byte layout. The fault record (`irqf_rec_t`, 32 bytes, `_Static_assert`) and the mirror files are written in host byte order, so a big-endian target could not read a little-endian target's records. Records are never moved between targets |
| Wire protocol | between processes on one host only, in host byte order |
| `ClockCycles()` | converted with the system page `cycles_per_sec` |

## HAM (High Availability Manager)

Investigated on the target: there is no `ham` or `hamctrl` binary, no `/proc/ham`, and no HAM library on the image. HAM integration is therefore **BLOCKED** and has not been emulated.

**What exists instead**
- `irqf-guard` and `irqf-supervisor` for OWNED hosts.
- Service-restart survival for the client API. Drivers reconnect by themselves and fault records persist; this was tested in T24, P-tests and the 30-minute soak with 18 service kills.
- `irqf-boot.sh` for start-up. It was not run from a real boot sequence (L-70).

On an image with HAM, run `irqf-svcd` as a HAM-monitored entity with a restart action. Drivers need no change.