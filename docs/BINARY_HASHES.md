# Binary reference hashes (RC2 build 29 + demo addendum)

> **Framework branch note (feature/qnx-native-independent):** this document describes RC2 (build 29) as released on `main`. On this branch the Raspberry Pi/PL011 files moved to `adapters/rpi4_pl011/` (`uart/` → adapter, `qnx/irqf_drv.c` → adapter, `tests/hw/` → `adapters/rpi4_pl011/tests/hw/`, `tools/irqf-demo.sh` → `adapters/rpi4_pl011/demo/`, `build/build_native.sh` → `adapters/rpi4_pl011/build/build_rpi4_legacy.sh`). Full path map: `docs/PLATFORM_INDEPENDENCE_AUDIT.md` section 4. Build-29 binaries are byte-reproducible only from `main`.

The **public repository is source-only.** The QNX binaries are not redistributed there, because QNX's redistribution terms for toolchain-built binaries could not be confirmed. The offline submission package contains them in `bin/`.

The binaries are **reproducible**. Rebuilding on the target with `build/build_native.sh` (release and `test` variants) produces byte-identical files (`evidence/demo/final/F02_pi_integrity_run2.txt`, `R01_recheck_after_pi_restart_integrity.txt`).

Each binary is dynamically linked against the target's `libc.so.6`, `libm.so.3`, `libregex.so.1` and `libgcc_s.so.1`.

## Build 29 (AArch64, QNX 8.0.0, QNX clang 22.1.8, `-std=c11 -D_QNX_SOURCE -O2 -g -Wall -Wextra -Werror`)

| Binary | Bytes | SHA-256 |
|---|---|---|
| `devc-irqf` | 181360 | `81a5faa72a133d89b7fdce2650844c1ae745caafd46eef2c1fe356652ae3571b` |
| `devc-irqf-test` | 183536 | `894379911c9d7c8e56950a70754e63400760240c3d3222e35c2e2a4a95a9b93b` |
| `irqf-guard` | 62352 | `e401d925d79d4c1c228f7d3c128a0da3697a242635bd36f914ab05c3941b5f6d` |
| `irqf-ledgerd` | 95456 | `4ca8fa83a3de7e589c8b48f3aab13b8b9be978d19a7fad1c67dca0e2cc41f373` |
| `irqf-supervisor` | 38608 | `fc5738be0babb6562514c4b5d725143d0c9188e3907a1bb7c6abb9d2b2024fab` |
| `irqf-test-core` | 219376 | `05202a3989b5eea0b8b5d727e73f8aa663d1b5595fb474b5ffee07802a4c85de` |
| `irqf-timing` | 23528 | `79bab55ff2e67c5c6c7907766f3b8c811e5ee8c6aa82c0eed4f51f7573269ba3` |
| `pl011-clkprobe` | 20288 | `1326139ae4eca7460348ec101424008336f908cb0c62be90c627226c35b8afe6` |
| `pl011-peek` | 13640 | `e319434f6c6de8cb2a329f24cb30336744ca715194b1a4ad3a9f815242741210` |

`devc-irqf-test` is `devc-irqf` built with `-DIRQF_TEST`. It enables the synthetic fault-injection options `-x`, `-K` and `-H`.

## Demo addendum (`tools/build_demo_tools.sh`; build log `evidence/demo/B2_build_demo_tools_with_sigdfl.txt`)

| Binary | Bytes | SHA-256 |
|---|---|---|
| `irqf-tele` | 61424 | `35fa3638af33559112722fa537d2d3c1557c3516c16b3668137cf39d58e89333` |
| `irqf-sigdfl` | 13232 | `c5bc3e06d23b9b03ac76151cb70627329115b3ccbec5b19892200fd2256fdd72` |

## Verify a rebuild on the target
```
cd ~/irqf && sh tests/hw/final_integrity_check.sh     # rebuilds into /tmp and compares with the deployed binaries
sha256sum /data/IRQ-Fence/bin/* /data/IRQ-Fence/demo/bin/*
```