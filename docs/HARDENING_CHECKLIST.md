# Hardening checklist: L-01 … L-66 → tasks (final engineering completion pass)

Each known limitation is mapped to a task of this pass and to its outcome. Status words:

- **DONE**: changed and tested on the target, with evidence.
- **MEASURED**: quantified, with evidence. The behaviour was not changed.
- **DOCUMENTED**: still a limitation, with an exact statement.
- **BLOCKED**: needs something this environment does not have, or an approval.
- **CLOSED**: resolved before this pass.
- **N/A**: concerns the RC1/RC2 PL011 driver, which is frozen (build 29). It is not changed on this branch.

Evidence paths are under `evidence/hardening/` unless stated. The target throughout is a Raspberry Pi 4B running QNX 8.0.0 on AArch64.

| ID | Subject | Task in this pass | Status | Evidence / where |
|---|---|---|---|---|
| L-01 | no SDP, nothing compiled | — | CLOSED (RC1) | native builds on the target |
| L-02 | C tests never run | — | CLOSED (RC1) | — |
| L-03 | no SSH path | — | CLOSED (RC1) | — |
| L-04 | vector/ownership unknown | — | CLOSED (RC1) | — |
| L-05 | privileges | — | CLOSED (RC1) | — |
| L-06 | UART2–5 gating | — | CLOSED (RC1) | — |
| L-07 | API facts from installed headers only | platform task: compile-only checks against the installed headers for other architectures | DOCUMENTED | `QNX_API_COMPATIBILITY.md`, `cross_compile.txt` |
| L-08 | io-char and HAM not implemented | HAM investigation (task 9) | BLOCKED: HAM is absent from the image (no `ham`, `hamctrl`, `/proc/ham`); not emulated | `SUPPORTED_QNX_VERSIONS.md` §HAM |
| L-09 | guard did not update mirror | — | CLOSED | — |
| L-10 | seqlock data race | — | CLOSED | — |
| L-11 | `c`, `c_o` assumed | — | CLOSED | — |
| L-12 | PL011 TX interrupt untested | — | CLOSED | — |
| L-13 | books not read | — | DOCUMENTED (unchanged) | — |
| L-14 | proposal zip absent | — | DOCUMENTED (unchanged) | — |
| L-15 | 1 ms tick | performance methodology | MEASURED (unchanged; changing the tick is a system-wide change) | `PERFORMANCE_METHODOLOGY.md` |
| L-16 | latch persistence 24–35 ms | persistence and liveness tasks (5, 6) | MEASURED: in `irqf-svcd`, one record write (fsync) takes up to 231 ms on SD and blocks every driver for that long (**L-68**) | `bench.txt`, `soak30.txt` |
| L-17 | kernel is 8.0.0 | version investigation (task 3) | DOCUMENTED: 8.0.0 only; the version guard is kept | `SUPPORTED_QNX_VERSIONS.md` |
| L-18 | diagnostic instrumentation in RC2 driver | — | N/A (RC2 frozen) | — |
| L-19 | internal loopback only | — | DOCUMENTED (unchanged; no external wiring available) | — |
| L-20 | 48 MHz UARTCLK assumed | — | N/A (RC2 frozen) | — |
| L-21 | reboot never tested | boot integration (task 8) | BLOCKED: the boot entry point and lifecycle were tested by hand. A reboot needs the owner's approval | `lifecycle.txt` L2, L10 |
| L-22 | no `qcc` from Windows | SDP cross-compile (task 3) | BLOCKED: no SDP on any host available | — |
| L-23 | vector 153 shared by the PL011s | — | DOCUMENTED (adapter-specific) | — |
| L-24 | driver runs as root | privileges (task 8) | DOCUMENTED: `irqf-svcd` needs no interrupt ability; an ability-restricted service is not done (L-62) | `GENERIC_DEPLOYMENT_GUIDE.md` |
| L-25 | quiesce only on catchable signals | crash tests | MEASURED on the framework: SIGKILL of a driver in SERVICE/PROBE is evidence (T22); the device stays as left (L-59) | `rdi.txt` T22 |
| L-26 | ledgerd memory only | — | N/A (RC2 component) | — |
| L-27 | ledger writes unauthenticated | security audit (task 4) | DOCUMENTED. The framework's state directory is 0700 root. Records carry a CRC-16 for corruption detection, not authentication | `SECURITY_AUDIT.md` |
| L-28 | 8.0.0 only | task 3 | DOCUMENTED | compatibility matrix |
| L-29 | `/dev/ser9` not io-char | — | N/A (RC2) | — |
| L-30 | timers tick-bound | — | MEASURED (unchanged) | — |
| L-31 | K × lateness < W | — | DOCUMENTED (unchanged) | — |
| L-32 | no physical storm | — | BLOCKED: needs external wiring or a signal generator | — |
| L-33 | no sanitizers | — | BLOCKED: no sanitizer runtime on the target or the host | — |
| L-34 | books partly read | — | DOCUMENTED | — |
| L-35 | guard not supervised | boot/HAM (tasks 8, 9) | BLOCKED (no HAM). The service survives a restart instead (T24, P-tests, soak) | — |
| L-36 | power-cut durability untested | persistence (task 5) | BLOCKED: no power-cut rig. Restart, corruption, missing-record and wiped-directory recovery are tested instead (P01–P13) | `persistence.txt` |
| L-37 | pid reuse | — | N/A (RC2 ledger) | — |
| L-38 | 32-bit seqlock sequence | — | DOCUMENTED | — |
| L-39 | no `_FORTIFY_SOURCE` | — | DOCUMENTED (system-header defect) | — |
| L-40 | pty termios polled | — | N/A (RC2) | — |
| L-41 | supervisor not supervised | — | BLOCKED (no HAM) | — |
| L-42 | D14 root cause unknown | — | N/A (RC2) | — |
| L-43 | P12 lost bytes | — | N/A (RC2) | — |
| L-44 | statistics cap 4096 | performance methodology | DOCUMENTED. The new `irqf-svcd` statistics ring keeps the last 65 536 samples, and the stop line says how many | `irqf_svc_server.h` |
| L-45 | no kernel interrupt latency | performance (task 10) | DONE in part: a kernel-trace decoder (`tools/irqf_kev_latency.c`) measures kernel INT_DELIVER → driver pulse → decision → done on the real PL011 (n = 300). Interrupt assertion → kernel entry is still NOT measured | `latency_trace.txt` |
| L-46 | generator limit | — | N/A (RC2) | — |
| L-47 | Makefiles never run | task 3 | BLOCKED (no SDP) | — |
| L-48 | grep filtering in harness | master script (task 11) | DONE for the framework: every item's full output is kept in `logs/<id>.log` | `tests/run_all_validation.sh` |
| L-49 | one board, one boot, short runs | soak (task 6) | MEASURED: 30-minute soak, 187 cycles, 62 driver crashes, 18 service kills, no leak. Still one board and one boot | `soak30.txt` |
| L-50 | SIGHUP-ignored RESET | — | CLOSED in the framework host. RC2 keeps it (frozen) | — |
| L-51 | polling driver latency | — | DOCUMENTED | — |
| L-52 | one receive thread, 32 registrations | concurrency (task 6) | MEASURED: 32 drivers × 1 kHz = 64 k msgs/s, RTT p99 297 µs; unpaced saturation about 80 k msgs/s; the 33rd registration fails with `IRQF_E_NOSPC` (T26). The limit was not raised: the measurement shows no need, and the fsync stall (L-68) dominates | `bench.txt`, `rdi.txt` T26 |
| L-53 | OBSERVED advisory | modes (task 7) | DONE (test). T21 shows OBSERVED gets advice only and no directive ever masks | `rdi.txt` T21 |
| L-54 | hang/crash evidence rule | liveness (task 6) | DONE (test). T22 crash in PROBE counts as evidence; T24 svcd killed mid-SERVICE | `rdi.txt` |
| L-55 | branch binaries differ from build 29 | — | DOCUMENTED (by design). Build-29 binaries on the target are untouched | — |
| L-56 | no third-party driver | third-party integration (task 2) | BLOCKED / PENDING: no third-party QNX driver source is available. The policy and steps are in `QNX_DRIVER_INTEGRATION.md` §Third-party drivers | — |
| L-57 | heartbeat is a message lease | — | DOCUMENTED (unchanged) | — |
| L-58 | service cannot mask a line it does not own | modes (task 7) | DOCUMENTED + component table (who masks, who switches the source off) | `QNX_DRIVER_INTEGRATION.md` |
| L-59 | device state after SIGKILL | — | DOCUMENTED (unchanged) | — |
| L-60 | API 1 clients refused | — | DOCUMENTED | — |
| L-61 | history not persisted | — | DOCUMENTED (unchanged) | — |
| L-62 | root is operator | security audit | DOCUMENTED (unchanged) | — |
| L-63 | boot start untested | boot integration (task 8) | DONE in part: `irqf-release.sh` (install, upgrade, rollback), `irqf-boot.sh`, duplicate refusal, stale pid file, missing state file system, and automatic rollback of a failing upgrade are all tested (32/32). A real boot is BLOCKED (needs a reboot) | `lifecycle.txt` |
| L-64 | SDP build untested | task 3 | BLOCKED (no SDP). x86_64 compile-only and ABI layout checks pass on the target's own clang | `cross_compile.txt` |
| L-65 | sample uses synthetic source | — | DOCUMENTED. The PL011 backend is the only hardware backend | — |
| L-66 | short validation | soak + load (task 6) | MEASURED: 30-minute soak and a 32-driver load test. Hours-long runs are not done | `soak30.txt`, `bench.txt` |

## New limitations found in this pass

These are listed in full in `KNOWN_LIMITATIONS.md`:

- **L-67**: without `strict_state`, a wiped *and empty* state directory looks like a first start.
- **L-68**: the synchronous record fsync stalls the single receive loop.
- **L-69**: the ungoverned fail policy only rate-limits; it has no quarantine.
- **L-70**: the boot hook has not been run at a real boot.
- **L-71**: only x86_64 compiles; the 32-bit targets are not supported by the QNX 8.0 headers.
- **L-72**: RFC 1918 addresses remain in the git history.

## Mission tasks without an L-ID

| Task | Status |
|---|---|
| 2 third-party driver | PENDING: no driver available; documented policy only |
| 3 platform | AArch64 QNX 8.0.0: full. x86_64: compiles, with the same ABI layout. Links/runs: BLOCKED. SDP, 8.0.5 and 7.x: BLOCKED |
| 4 security audit | DONE: `SECURITY_AUDIT.md` |
| 5 persistence/recovery | DONE except power loss (BLOCKED) |
| 6 liveness/concurrency | DONE / MEASURED |
| 7 modes and ownership | DONE (T21, T25, component table) |
| 8 boot integration | DONE except a real boot (BLOCKED, approval) |
| 9 HAM | BLOCKED (absent) |
| 10 performance methodology | DONE: `PERFORMANCE_METHODOLOGY.md` |
| 11 master validation script | DONE: `tests/run_all_validation.sh` |
| 12 documentation | DONE: see the release checklist |
