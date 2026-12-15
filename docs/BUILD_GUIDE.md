# Build Guide

> **Framework branch note (feature/qnx-native-independent):** this document describes RC2 (build 29) as released on `main`. On this branch the Raspberry Pi/PL011 files moved to `adapters/rpi4_pl011/` (`uart/` → adapter, `qnx/irqf_drv.c` → adapter, `tests/hw/` → `adapters/rpi4_pl011/tests/hw/`, `tools/irqf-demo.sh` → `adapters/rpi4_pl011/demo/`, `build/build_native.sh` → `adapters/rpi4_pl011/build/build_rpi4_legacy.sh`). Full path map: `docs/PLATFORM_INDEPENDENCE_AUDIT.md` section 4. Build-29 binaries are byte-reproducible only from `main`.

## 1. Primary route: native build on the Pi (verified)

The QNX 8.0 image ships a C toolchain (`cc`/`gcc` = QNX clang 22.1.8). Nothing is installed or changed on the OS. Build in the user's own tree `~/irqf`; it needs no privilege.

From PowerShell on the host: copy the tree, then build, test and deploy in one step:

```powershell
$env:IRQF_PI_HOST = "<PI_ADDRESS>"   # from build/pi_target.conf
scp -i $HOME\.ssh\irqfence_qnx -o MACs=hmac-sha2-512 -r core uart qnx guard ledger telemetry tests tools build qnxuser@$env:IRQF_PI_HOST:irqf/
# send a script on stdin (avoids PowerShell 5.1 quote mangling):
"cd ~/irqf && sh build/rebuild_deploy_native.sh" | ssh -i $HOME\.ssh\irqfence_qnx -m hmac-sha2-512 qnxuser@$env:IRQF_PI_HOST 'sh -s'
```

`build/rebuild_deploy_native.sh` does the following:
1. Builds the `-DIRQF_TEST` variant and keeps it as `devc-irqf-test`.
2. Builds the release.
3. Runs `irqf-test-core`.
4. Copies the five binaries to `/data/IRQ-Fence/bin` (`devc-irqf`, `devc-irqf-test`, `irqf-guard`, `irqf-ledgerd`, `irqf-test-core`).
5. Prints their cksums.

Any failure prints `BUILD_FAILED`, `TESTS_FAILED` or `DEPLOY_FAILED` and exits non-zero.

Build only (outputs in `./out/native`):

```
sh build/build_native.sh          # release
sh build/build_native.sh test     # + -DIRQF_TEST (-x, -K)
```

Flags: `-std=c11 -D_QNX_SOURCE -O2 -g -Wall -Wextra -Werror`. All sources compile warning-free (`evidence/qnx_build/`).

The read-only register tool is built separately: `cc -std=c11 -D_QNX_SOURCE -O2 -Wall -Wextra -Werror -o out/native/pl011-peek tools/pl011_peek.c`.

Builds are reproducible: builds 16 and 17 of identical sources produced identical cksums. A comment-only change does change the cksum, because DWARF 5 embeds source MD5s.

## 2. Cross-build from Windows (blocked)

`build/build_qnx.ps1` and `build/Makefile.qnx` drive `qcc -Vgcc_ntoaarch64le` from an SDP 8.0.5 install. The SDP is not on the host (L-22), so this route has never run.

## 3. Reference model (host)

```
"%LOCALAPPDATA%\Python\bin\python.exe" -I tests\model\irqf_model.py
```

This checks the algorithm only (16/16). The C suite runs on the target (125/125).

## RC1 build (on the target)

From Windows: copy the tree to `~/irqf` (`Send-Pi` or scp to `$env:IRQF_PI_HOST`, default <PI_ADDRESS>). Then on the Pi:

    cd ~/irqf && sh build/rebuild_deploy_native.sh; echo exit=$?

The script prints the UTC stamp, the source SHA-256 manifest, compiler version and CFLAGS, and the full compiler output for both variants. It runs `irqf-test-core`, keeps the old binaries in `/data/IRQ-Fence/bin_prev/<stamp>/`, deploys seven binaries and prints their sha256 and cksum. It ends with `DEPLOY_OK`, or `BUILD_FAILED` / `TESTS_FAILED` / `DEPLOY_FAILED` and a non-zero exit. Nothing is filtered.
## RC2 build (on the target, build 29)
- Same route as RC1: `sh build/rebuild_deploy_native.sh` on the Pi in `~/irqf`. It prints the source manifest, compiles every binary with `-std=c11 -D_QNX_SOURCE -O2 -g -Wall -Wextra -Werror` with the full compiler output visible, runs `irqf-test-core` (must print `0 failed`), and only then deploys, after copying the current binaries to `/data/IRQ-Fence/bin_prev/<UTC>`. Any failure prints `BUILD_FAILED` or `TESTS_FAILED` and deploys nothing.
- New binaries: `irqf-supervisor`, `pl011-clkprobe`.
- New sources:
  - `core/irqf_stats.c` (in CORE)
  - `ledger/irqf_ledger_store.c` (ledgerd, tests)
  - `supervisor/irqf_sup_fsm.c` (supervisor, tests)
  - `qnx/irqf_pty.c` (devc-irqf)
- `build/Makefile.qnx` and `build/Makefile.host` list the RC2 sources but have **not been run** (no SDP, no host compiler: L-47).
- Optional checks used for Phase 5:
  - `cc --analyze` per file
  - `scan-build sh build/build_native.sh`
  - `-fstack-protector-strong` (works)
  - `_FORTIFY_SOURCE` does not compile on this image (L-39)
