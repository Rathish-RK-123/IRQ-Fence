# Known Limitations

## Open

| ID | Limitation | Impact | Way out |
|---|---|---|---|
| L-07 | API facts come from the installed QNX 8.0 headers (authority tier 2). The official 8.0.5 docs (tier 1) were not consulted from this environment | Semantics beyond the prototypes (e.g. exact `TIMER_PRECISE` behaviour) are inferred | Check the QNX 8.0 docs |
| L-13 | Books B3–B6 not read: no PDF text tool on the host or the target, and the library install was refused | Book knowledge is limited to Barr and the 2015 QNX app guide | Install Poppler, or approve a PDF library |
| L-14 | `irqfence-final.zip` cited by the proposal is absent | The proposal's host results cannot be reproduced | Supply the zip |
| L-15 | **1 ms system tick.** `ClockPeriod` = 1 ms. Token timers armed with `TIMER_ABSTIME\|TIMER_PRECISE` still fire 0.1–1.0 ms late (mean 0.71 ms); `TIMER_PRECISE` is accepted but shows no measurable effect | Storm detection takes 6.4 ms on the target (model with an ideal timer: 1.81 ms). The proposal's E1 ≤ 10 ms is still met. Under a storm the pass rate still averages 1/τ (≈ 4000/s observed), but delivered in clumps of 3–4 passes per tick | Lowering the system clock period is a **system-wide configuration change**. It was not done; it needs your approval |
| L-16 | Latch persistence (shm + mirror fsync on the SD card) takes 24–35 ms | Containment (mask + source off) happens first, at 6.4 ms. A power cut inside that window loses only the new strike count, never the containment | Acceptable. The order is enforced in the action loop |
| L-17 | The kernel reports **8.0.0** (`uname`, `pidin info`); the project names 8.0.5 | Facts are tied to the installed 8.0.0 headers | Confirm which release is installed |
| L-18 | The release driver includes diagnostic instrumentation: per-run histograms, a 160-entry first-episode event timeline and a 64-entry transition trace, all printed at exit | A few kB of static memory; the timeline is printed only after a quarantine | Gate it behind a flag for production |
| L-19 | All UART testing uses the PL011 **internal loopback** (`UARTCR.LBE`): real interrupts and the real UART block, but no pins or line drivers | External-line faults (noise, break storms on a wire) are not exercised | A jumper wire on UART2 pins needs a `config.txt` pin-mux overlay: a boot change that needs your approval |
| L-20 | `DD-09`: divisor 26/3 assumes a 48 MHz UARTCLK. Never verified | Irrelevant in loopback (both ends share the clock); matters for real pins | Read the clock from the DT or firmware |
| L-22 | `qcc` cross-build from Windows is still impossible (no SDP on the host) | Builds happen on the Pi | Install SDP 8.0.5 on the host (licence) |
| L-23 | The vector 153 line is shared by all five PL011s on the BCM2711. IRQ-Fence attaches it **EXCLUSIVE** | While IRQ-Fence runs, no other driver can attach a PL011. None does today (verified with `pidin irqs`) | Coordinate before adding a `devc-serpl011` |
| L-24 | The driver runs as root (`sudo -n`), because INTERRUPT, MEM_PHYS and IO are root-only abilities | Larger trust surface than a secpol type | A secpol type (future work) |
| L-08 | Not implemented: io-char `/dev/ser9` (E4) and HAM heartbeat (I4/E7), both **blocked by the image** (no `libio-char`/`sys/iochar.h`; no `ham`/`libham`); separate control/reporter threads; a secpol type | E4 and E7 are not demonstrable on this image | An image with the SDP's io-char and HAM |
| L-25 | The crash quiesce handler (DD-26) runs only for catchable fatal signals. **SIGKILL** (or a kernel kill) cannot be caught, so the UART source stays enabled after such a death | The line then depends on the kernel's detach behaviour, which is not confirmed from QNX docs | The guard could quiesce the UART itself after any death (it would then need MEM_PHYS) |
| L-26 | `irqf-ledgerd` keeps the ledger in memory only and is not supervised. If it restarts, running drivers keep their admissions open on a dead descriptor and the new instance starts empty | Budget could be over-admitted after a ledger restart | Persist the ledger, or have drivers re-admit when they see EBADF |
| L-27 | Ledger writes are not authenticated beyond file mode (default 0600, root) | Any root process may admit | A secpol type for the ledger path |

## Resolved this session (with evidence)

| ID | Was | Resolution |
|---|---|---|
| L-01 | No QNX SDP on the host, nothing compiled | The target has a native QNX clang 22.1.8 toolchain. Everything is built on the Pi with `-Werror` (`evidence/qnx_build/`) |
| L-02 | C test suite never run | `irqf-test-core` runs on the target: 125/125 |
| L-03 | No SSH path; the Pi was unreachable | Key authorised by you; the Pi is at <PI_ADDRESS> (`build/pi_target.conf`; `.42` and `.50` are obsolete) |
| L-04 | Vector and ownership unknown | `sudo pidin irqs`: PL011 line = vector 153 (0x99), **unowned**; console = `devc-serminiuart` on 0x7d. Attach verified `-NX--` |
| L-05 | Privileges | `qnxuser` has passwordless `sudo -n`. The driver runs as root (see L-24) |
| L-06 | UART2–5 might be gated | All five PL011s answer with reset values (`evidence/pi/pl011_peek_2.txt`); no overlay is needed for loopback |
| L-09 | The guard did not update the mirror | Fixed: `irqf-guard -m`, verified in S3 |
| L-11 | `c`, `c_o` assumed | `c` measured: mean ≤ 2.4 µs, max 7 µs. `c_o` not separated (TEST_RESULTS §2) |
| L-12 | PL011 TX-interrupt behaviour for S1 untested | Verified: TXMIS (0x020) stays asserted while uncleared; the stuck source works |
| L-10 | Seqlock payload was a C11 data race | Fixed: atomic relaxed words + Boehm ordering (DD-23); stress test on 4 cores, 0 torn (build 19+) |
| L-21 | Real reboot never tested | An unplanned power loss happened; latch survival verified afterwards (RECOVERY_REPORT §4) |
| E8 part of old L-08 | Ledger resource manager not implemented | `irqf-ledgerd` implemented and tested on the target (E8, I2) |

## RC1 status changes (2026-12-15)

- **L-24 mitigated:** with `-u uid:gid` the driver (and `irqf-ledgerd`) drop to a non-root identity after attach, keeping only IO, INTERRUPT and HIGH_RESOLUTION_TIMER (U1, I2 in `evidence/rc1/FINAL_regression_rc1_build25.txt`). Start-up still needs root, and without `-u` it stays root.
- **L-25 unchanged**, now also reachable through the guard's hang escalation (SIGKILL when SIGABRT is ignored); the guard prints a warning.

| ID | Limitation | Impact | Possible fix |
|---|---|---|---|
| L-28 | QNX version is **8.0.0**; 8.0.5 is not installed and not tested | No 8.0.5 claim | Run the regression on 8.0.5 |
| L-29 | `/dev/ser9` is a raw byte device, not io-char: no termios (`stty`: "Not a terminal device"), no `select`/`ionotify`, at most 8 blocked readers | Clients needing a tty cannot use it | Port to io-char when available |
| L-30 | Timers are tick-bound (1 ms): about 750 µs lateness, TIMER_PRECISE ineffective | Containment ≈ K × 0.8 ms ≈ 6.4 ms; it cannot be made faster without changing ClockPeriod (not done) | Use a smaller K, or approve a smaller ClockPeriod |
| L-31 | Storm detection requires K × timer lateness < W (8 × L < 20 ms) | If the IST is starved (e.g. `-S` below the load), storms go undetected (D13) | FIFO default; `-S` refuses values < 11 |
| L-32 | Only the internal PL011 loopback was exercised; there is no external wiring, line noise or GPIO-driven storm | Real external faults untested | Pin-mux change (needs approval) and a fault generator |
| L-33 | No sanitizer runs (unsupported on target, no host compiler) | Race-freedom rests on the C11 design, code review and stress tests, not tool proof | TSan on a host build with an SDP |
| L-34 | Books B3/B5 only partly read; B6 file is a 31-page excerpt; B4 (Linux) deliberately not used | Book knowledge is limited to the pages listed in BOOK_INVENTORY | Read further pages |
| L-35 | `irqf-guard` itself is not supervised (no HAM, boot script not modified) | Guard death leaves the driver unsupervised | Boot-script respawn (approval) or HAM |
## RC2 status changes (2026-12-15, build 29)

- **L-26 resolved:** the ledger is persisted (A/B slots, CRC-32, fsync + rename) and restored as orphans with pid checks. Adoption prevents double admission (LEDGER_PERSISTENCE.md; L1–L13 in `evidence/rc2/FINAL_ledger_persistence_build29.txt`). The residual gaps are L-36 and L-37.
- **L-35 mitigated:** `irqf-supervisor` restarts a failed or hung guard, after stopping its orphaned driver, under a bounded policy (SUPERVISOR_DESIGN.md; S0–S10). The supervisor itself is unsupervised (L-41).
- **L-29 mitigated, L-08 (io-char) still BLOCKED:** `devc-irqf -P` exposes the line as a genuine devc-pty tty with termios mapped to the PL011. It is **not** a native io-char driver (IOCHAR_INTEGRATION.md §5).
- **L-20 partly resolved:** UARTCLK ≈ 48 MHz is consistent with the measured 10-bit frame of 84–88 µs (expected 86.8 µs at 115200; `D1_uart2_clock_probe.txt`, self-test lines). Only the loopback path was used.
- **L-13 superseded by L-34:** B5 pages are now read through the Windows PDF renderer (BOOK_INVENTORY RC2 update).
- **L-33 unchanged:** static analysis and a stack-protector build were run; sanitizers remain unavailable.

| ID | Limitation | Impact | Possible fix |
|---|---|---|---|
| L-36 | Ledger durability across a **power cut during a save**, and **reboot persistence**, are untested (no reboot without approval). The directory `fsync` result is ignored | Proven only for process restarts; after a real reboot the record is deliberately ignored (boot id) | Approved power-cut test |
| L-37 | Orphan ownership relies on pids: a pid reused within the 1 s sweep keeps a dead load reserved until that process exits. `devc-irqf` does not re-admit after a ledgerd restart | Over-reservation (never over-commit), bounded by the life of the reusing process | Driver reconnect with adoption; a boot-scoped process identity |
| L-38 | The seqlock sequence is 32-bit | A reader preempted across 2^31 writes (~6 days at the maximum rate) could accept a torn snapshot | 64-bit sequence (layout change) |
| L-39 | `_FORTIFY_SOURCE` cannot be used: the system header `neutrino_chk.h` fails under clang 22 (`__bvap_len` undeclared) | No fortified libc checks | Toolchain or header fix from QNX |
| L-40 | pty bridge: termios changes are polled (≤ 50 ms, or on RX activity); no modem lines, break or parity/framing events through the pty; `tcdrain` waits for the pty, not the wire; a lost CFG doorbell delays a change until the next one | Not equivalent to a native io-char driver | Native io-char glue when the SDK is available |
| L-41 | `irqf-supervisor` itself is not supervised (no HAM; startup scripts not modified, by directive) | Its death leaves the guard and driver unsupervised (they keep running) | HAM, or a boot-script respawn (approval) |
| L-42 | **D14 root cause unknown:** the first observation (L13 run 1: transmitter not shifting, 0 IRQs, tx 32) was transient. The stranded-FIFO mechanism was reproduced and fixed, but it is not proven to be the *only* cause | A different stall would be caught by the start/probe self-test (start refused, `selftest_fail` counted), not prevented | Longer soak; capture registers at the next occurrence |
| L-43 | P12 (storm behind the tty): 6 of 120 generator bytes were not received (rx 114, tx 120); without the bridge (C3) rx = tx = 120. **Cause not determined**; candidates are the FIFO flush of the start-up format application (cfg_applied=1) or of a probe | Loss observed only in the fault path behind the tty | Instrument the flush points; repeat P12 |
| L-44 | Statistics keep the first 4096 samples per series; percentiles of longer runs (C2c, n = 8864) cover only those | Tail percentiles of long runs are approximate (min/mean/max are exact) | Reservoir sampling or HDR histogram |
| L-45 | No kernel interrupt latency: no trace decoder (`traceprinter`/`libtraceparser`) on the image | Only user-space dispatch and handler times are reported | Decode a `tracelogger` capture on an SDP host |
| L-46 | Driver option `-g` (test generator) is limited to 32 B per 50 ms tick | The generator cannot produce more than ~640 B/s; maximum traffic is produced through the tty instead (C2c, X1) | — (by design) |
| L-47 | `build/Makefile.qnx` and `build/Makefile.host` were updated for RC2 but **never run** (no SDP, no host compiler). Only `build/build_native.sh` is proven | The makefiles may contain errors | Run them on an SDP host |
| L-48 | Harness scripts other than `rc2_timing.sh` still filter driver output with `grep` (each test prints the lines it asserts and the scenario fails visibly if they are missing, but not every exit code is printed) | A failure could show as a missing line rather than as an exit code | Apply the `rc2_timing.sh` H2 `run()` pattern everywhere |
| L-49 | All RC2 results come from one board, one boot (Dec 15 01:14:35 UTC) and runs of seconds to a minute | No long-term soak | Hours-long soak run |
| L-50 | **Found by the terminal-demo validation:** devc-irqf (build 29) receives operator RESET as SIGHUP through `sigwait()`. If SIGHUP is *ignored* when the driver starts (inherited from `nohup` or `trap '' HUP`, which survive `sudo` and `exec`), the kernel discards the signal and the RESET is silently lost; the line stays LATCHED (A/B on the Pi: `evidence/demo/T07_sighup_ignored_ab_test.txt`). The same applies to `tests/hw/regression_rc1.sh` S2 when its shell ignores SIGHUP (`evidence/demo/V1_*`) | RESET does nothing when the driver is started from a SIGHUP-ignoring context; the driver prints no error | Demo addendum: the `irqf-sigdfl` launcher restores the default disposition before exec. Proper fix (next release, not build 29): `signal(SIGHUP, SIG_DFL)` before blocking it in the driver, or a RESET path that does not use a signal |
| L-51 | **Framework branch:** a DRIVER_MANAGED driver that *polls* for directives instead of using notification only gets a held event released at its next poll. With the default `hold_window` (20 ms) a 10 ms poller can never collect `k_defer` (8) holds in the window: its storm is rate-limited (~500 events/s measured), never quarantined | A polling driver with default policy is throttled but not contained | Integration contract: `hold_window_ns >= k_defer x poll period` (`docs/QNX_DRIVER_INTEGRATION.md` A.2), or use notification |
| L-52 | **Framework branch:** `irqf-svcd` serves all registrations from one receive thread; at most 32 registrations per instance | A slow request delays the others; large systems need several instances (names) | Thread pool with per-registration serialisation |
| L-53 | **Framework branch:** OBSERVED mode is advisory: IRQ-Fence cannot enforce anything on a driver that does not accept directives | A storm in an OBSERVED driver is reported, not contained | Driver gains MASK_LINE/SOURCE_CTL + ADMISSION and registers DRIVER_MANAGED |
| L-54 | **Framework branch:** a DRIVER_MANAGED driver that dies while *not* holding a SERVICE or PROBE directive is not counted as device evidence (I1, same rule as the RC2 guard); a hang inside the driver is invisible to the service (no heartbeat in the protocol) | Hangs in a driver-managed service routine are detected only if the driver's own supervision (or `irqf-guard` around it) detects them | Heartbeat/lease in the client protocol |
| L-55 | **Framework branch:** sources moved (`uart/`, `qnx/irqf_drv.c`, `tests/hw`, `build/build_native.sh` → `adapters/rpi4_pl011/`) and `core/irqf_fsm.c` gained two functions, so binaries built on the branch never match the build-29 hashes (DWARF embeds source paths/MD5s) | Byte-identical build-29 reproduction only from `main` (`cec887c`); behaviour on the branch was shown equivalent by the full RC2 regression | — (by design) |
| L-56 | **Framework branch:** the client API was exercised only by the mock driver (in-process and separate processes); no third-party QNX driver was integrated; the only real device governed by the generic host is the Pi's PL011 in internal loopback | Integration effort and behaviour with real drivers are unproven | Integrate one production driver and validate on its hardware |
| L-50 (update) | **Fixed in the framework's generic host** (`fw/qnx/irqf_host.c`): signals are reset to `SIG_DFL` before being blocked and received in a dedicated thread; measured with SIGHUP ignored by the parent (`evidence/framework/framework_validation.txt` H3, `host_pl011_hw.txt` G3). The RC2 driver in `adapters/rpi4_pl011` is unchanged and keeps L-50 | — | — |
