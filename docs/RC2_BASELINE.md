# RC2 Baseline (Phase 0): RC1 preservation before any RC2 change

Date: 2026-12-15. Target: Raspberry Pi 4B, **QNX 8.0.0** (`uname`: `QNX qnxpi 8.0.0 2026/06/05`; the image is *not* 8.0.5), QNX clang 22.1.8, at the DHCP address in `build/pi_target.conf`. Boot of the session: `Dec 15 01:14:35 UTC 2026` (the Pi had power-cycled once more before RC2 work began; no reboot was performed by this work).

## 1. What was checked (read-only), and the result

| Check | Where | Result | Evidence |
|---|---|---|---|
| RC1 release directory: every MANIFEST entry hashed | Windows `release/IRQ-Fence-RC1/` | 167/167 OK, 0 bad | `evidence/rc2/P0_rc1_preservation_check.txt` (Windows lines) |
| RC1 ZIP hash unchanged | Windows `release/IRQ-Fence-RC1.zip` | `412679176c100034a7ef60dc1774d244309f49fc0630a9b2dbfdb77e1da6d406` (as released) | same |
| RC1 release copy on the Pi | `/data/IRQ-Fence/release/RC1/` | MANIFEST 167 OK / 0 not OK; ZIP hash identical | same |
| Deployed binaries = RC1 build 25 | `/data/IRQ-Fence/bin/*` vs RC1 `bin/` | all 7 **SAME** | same |
| Pi source = RC1 source | `~/irqf` vs RC1 `src/` | 36/36 OK | same |
| RC1 build-25 binaries archived on the target | `/data/IRQ-Fence/bin_prev/RC1_build25_20261215T012431Z/` | 7 files, sha256 = RC1 values (`e1e12f24…` devc-irqf, `776fd45c…` devc-irqf-test, `9f0defd3…` irqf-guard, `5176fe94…` irqf-ledgerd, `a1d73c13…` irqf-test-core, `a44e6924…` irqf-timing, `e319434f…` pl011-peek) | same |
| Full Windows tree backup | `%USERPROFILE%\Documents\IRQ-Fence-backups\RC2_start_20261215-065429` | robocopy rc 1 (files copied, no failures) | same |

Process note: the first run of this check could not save its output because `evidence/rc2/` did not exist yet. Only the read-only checks were re-run, and the evidence header says so. No result was discarded.

## 2. Rules followed from here on
- `release/IRQ-Fence-RC1/`, `release/IRQ-Fence-RC1.zip` and `/data/IRQ-Fence/release/RC1/` are never written to. RC2 goes to new paths (`release/IRQ-Fence-RC2*`, `/data/IRQ-Fence/release/RC2/`).
- Every deploy keeps the binaries it replaces in `/data/IRQ-Fence/bin_prev/<UTC stamp>/` (never deleted). A failed build or failed unit test prints `BUILD_FAILED` / `TESTS_FAILED` and stops before deploying (`build/rebuild_deploy_native.sh`). Full compiler output is in every build's evidence file.
- RC2 builds are numbered from **26**. Builds 26–29 are listed in `RC2_ENGINEERING_REPORT.md` §3.

## 3. Environment facts established for RC2 (read-only probes)

| Fact | Finding | Evidence |
|---|---|---|
| io-char | Linked **statically** inside `/proc/boot/devc-serminiuart` (its strings contain `io-char:` messages). There is no `libio-char*` and no `<sys/iochar.h>` anywhere | `P0_toolchain_and_iochar_investigation.txt` |
| devc-pty | `/system/bin/devc-pty` runs (root); `/dev/ptyp0..` and `/dev/ttyp*` exist; `posix_openpt`/`grantpt`/`unlockpt`/`ptsname` work; slave termios is visible on the master | `P3_pty_api_investigation.txt` |
| Static analyser | `cc --analyze` and `/system/bin/scan-build` work | P0 file; `P5_static_analysis_*.txt` |
| Sanitizers | `-fsanitize=address`, `undefined` and `thread` are **not supported** by this target toolchain | P0 file |
| Hardening | `-fstack-protector-strong` works. `-D_FORTIFY_SOURCE=1/2/3` **fails** in the system header `neutrino_chk.h` (`__bvap_len` undeclared) for any file that includes `<sys/neutrino.h>` | `P5_static_analysis_rerun.txt` |
| Tracing | `tracelogger` and `<sys/trace.h>` exist; **no** `traceprinter`, no `libtraceparser`, no `<sys/traceparser.h>`. Kernel trace events cannot be decoded on this image | `P0_trace_tools_and_pidin_visibility.txt` |
| Other tools | `gdb`, `dumper`, `slog2info` present; `valgrind`, `clang-tidy`, `lldb`, `kev` absent | P0 file |
| Process visibility | As `qnxuser`, `pidin` lists **only qnxuser's processes**; root-owned processes (`devc-pty`, drivers started with sudo) are invisible. Every "stray process" check must use `sudo -n pidin` (harness defect H1, fixed in all scripts) | `P0_trace_tools_and_pidin_visibility.txt`; `RC2_ENGINEERING_REPORT.md` §4 |
