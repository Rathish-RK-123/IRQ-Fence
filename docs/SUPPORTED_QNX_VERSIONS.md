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
