# IRQ-Fence: Engineering Report (2026-12-14, final)

## Summary

IRQ-Fence was built, deployed and verified on the real target:
- **Target:** Raspberry Pi 4B (BCM2711) running QNX 8.0.0. The kernel reports 8.0.0, not 8.0.5.
- **Build:** natively on the Pi with the image's QNX clang 22.1.8, `-Werror`.
- **Interrupt line:** the otherwise unused PL011 line, vector 153, attached EXCLUSIVE. The console and every other driver were left alone, and the Pi was never rebooted.

**Headline results** (final binaries, `evidence/hw/FINAL_regression_set_4.txt`):
- **125/125** C tests pass on QNX (QNX_TARGET_SOFTWARE_TEST).
- **Real interrupts.** UART2 in internal loopback: attach, a quiet line under the 50 ms sentinel, and 200–400 real RX interrupts. No false holds or quarantines (REAL_HARDWARE_INTERRUPT_TEST, REAL_UART_HARDWARE_TEST).
- **Storm containment, a synthetic stuck source** (a PL011 TX interrupt that is never cleared):
  - contained **6.4–6.9 ms** after onset (proposal E1: ≤ 10 ms);
  - backoff 100/200/400/800 ms, then **LATCHED** at strike 5;
  - pass rate bounded at 1/τ throughout (SYNTHETIC_FAULT_INJECTION).
- **Persistence:**
  - the latch survives a restart and loss of the shm object (mirror only);
  - a **corrupt** record now fails safe to LATCHED;
  - SIGHUP resets the line.
- **Guard:** deaths inside SERVICE count as device evidence; three of them latch the line and the mirror records it. Deaths while IDLE are only restarted.

## What testing on the real target changed

Seven defects were found by running on the Pi and fixed; TEST_RESULTS §4 has the full list. Four of them were design-level and would not have shown up off-target:
1. **D3, storm detection never fired on the target.** The original rule was "8 *consecutive* holds". On a 1 ms system tick the token timer fires ~0.7 ms late, the bucket refills, and token passes interleave every hold. The model, with ideal timers, had passed this case.
   - **Fix:** count holds in a 20 ms window (DD-04r). The model and the C tests now include the 1 ms-tick case.
2. **D1/D2, the BCM2711 PL011 is not a stock ARM PL011.** Its register blocks are 0x200 apart, so reading the PrimeCell ID faults, and IFLS resets to 0x492.
3. **D5, fail-open after a reboot.** With the shm blank, a corrupt mirror started the line ARMED. It now starts LATCHED.
4. **D7, latency reported wrongly.** The "time to quarantine" included 24–35 ms of SD-card fsync. Containment happens first and is now reported on its own.

## Measured (E3, partial)

| Quantity | Measured |
|---|---|
| Service pass `c` | ≤ 7 µs (assumed 30 µs) |
| Kernel re-delivery of a re-asserting line | mean 25 µs, max 0.6 ms |
| Timer lateness | 0.1–1.0 ms, because of the 1 ms tick |
| Latch persistence | 24–35 ms |

## Not done, and why

| Item | Reason |
|---|---|
| Real UART pins | Needs a `config.txt` pin-mux change and a verified UARTCLK. Boot config is not changed without your approval |
| Real reboot (E10) | Done by accident: an unplanned power loss (see the update below) |
| Finer system tick | `ClockPeriod` is system-wide; not changed (L-15) |
| io-char `/dev/ser9`, HAM (I4) | Blocked by the image; the ledger resource manager is now done (see the update below) |
| `qcc` cross-build | No SDP on the host; replaced by the native build |
| Books B3–B6 | No PDF text tool anywhere and the library install was refused; marked **Not read** |

## Feature status

See REQUIREMENTS_TRACEABILITY.md. In short:
- **REAL_HARDWARE_VERIFIED:** T1, T2/E1, backoff, U1, I5, G4, I1, corrupt→LATCHED, guard mirror, PL011 HAL. Where the fault is synthetic, the table says so.
- **QNX_TESTED:** G2, N1, record, mirror, seqlock, ledger arithmetic, budget check, clean timer.
- **NOT_IMPLEMENTED:** E4, E7, E8.

## Safety record

- Only vector 153 (unowned) was ever attached, and only by our process. It had 0 owners after every run.
- Console 0x7d was intact after every run.
- No reboot (BootTime constant), no boot or config change, no io-sock or driver change.
- The one crash was our own read-only tool, `pl011-peek` (SIGSEGV on an unmapped offset). It is recorded in `evidence/pi/pl011_peek_1.txt`.

## Update after the power loss (build 22, deployed)

The Pi lost power after build 18. All copies survived byte-for-byte (RECOVERY_REPORT.md), and the deployed binaries matched their recorded checksums. Work then continued:
- **Real reboot (E10).** The unplanned power loss doubled as the reboot test. Latched records came back LATCHED with their reasons, the corrupt record failed safe, and no record was modified.
- **C11 audit:**
  - the seqlock data race (old L-10) is fixed with atomic words; a 4-core stress test showed 0 torn snapshots;
  - the phase byte is now atomic;
  - the CRC is now race-free.
- **Lifecycle audit:**
  - a driver crash used to leave the UART source enabled (measured IMSC 0x450); a fatal-signal handler now masks it (IMSC 0 after a crash);
  - error paths after attach now release the line.
- **E8 ledger resource manager.** `irqf-ledgerd` is implemented and tested on QNX:
  - atomic refusal; a client cannot release another client's admission;
  - the budget is released on close and on client SIGKILL;
  - `devc-irqf -l` admits before attaching, and a second driver is refused before it ever touches the line.
- **Blocked by the image:**
  - HAM (I4/E7): no `ham`, `libham` or headers;
  - io-char `/dev/ser9` (E4): no `libio-char`.
- **Not read:** books B3–B6 (no PDF tooling anywhere).

Final regression on the deployed build 22 (`evidence/hw/FINAL_regression_set_6.txt`) passes:
- 157/157 target tests;
- R1–R3 and S1–S4;
- the L3 crash quiesce;
- the I2 ledger admission.

Containment was 6.42–7.01 ms.
## RC1 final acceptance (2026-12-15, build 25)

Evidence: `evidence/rc1/FINAL_regression_rc1_build25.txt` (all tests PASS), `evidence/rc1/native_build_25_deploy.txt`, `docs/SOURCE_CODE_AUDIT.md`, `docs/REAL_TIME_ANALYSIS.md`.

| # | Question | Answer |
|---|---|---|
| 1 | Exact QNX version tested? | **QNX 8.0.0** (`QNX qnxpi 8.0.0 2026/06/05-16:21:14EDT RaspberryPi4B aarch64le`). 8.0.5 is not installed and is **not** claimed (FINAL_ENVIRONMENT_ASSESSMENT) |
| 2 | Builds cleanly on the target? | **Yes.** Native QNX clang 22.1.8, `-Wall -Wextra -Werror`, both variants, rc 0, full logs (build 25) |
| 3 | C core passes its regression suite? | **Yes.** 270 passed, 0 failed on the target (seqlock 0 torn, ring 0 wrong). A host run is impossible (no host compiler) |
| 4 | UART driver fully integrated with QNX? | **Partly.** Real QNX resource manager `/dev/ser9` (open/read/write/blocking/unblock/close), verified with real clients over internal loopback. **Not io-char:** no termios or `select` (absent from the image). Not on external pins (pin muxing not changed) |
| 5 | Interrupt governance works on the target? | **Yes, REAL_HARDWARE_INTERRUPT_VERIFIED** on vector 153: legitimate traffic untouched (0 holds), token bucket, mask/unmask accounting (u1_viol 0) |
| 6 | Quarantine under synthetic fault injection? | **Yes.** Contained in 6.41–6.44 ms idle and under 4-core load (after the D13 fix); 5 strikes → LATCHED |
| 7 | Recovery works? | **Yes.** Backoff probe → PROBING → ARMED; operator RESET (SIGHUP) verified (S2); guard restarts (H2) |
| 8 | Persistent latch survives restart? | **Yes, across process restart** (shm and file mirror; mirror-only case S2; corrupt → fail safe S4). Survival of a planned reboot was not tested (needs approval). An unplanned power loss left the records intact |
| 9 | C11 concurrency race-free? | **By design and stress test, not tool-proven.** All shared data is `_Atomic` with documented orders (seqlock per Boehm; SPSC ring acquire/release). 4-core stress: 0 torn, 0 wrong. TSan is unavailable on the target |
| 10 | Ledger resource manager implemented? | **Yes, QNX_TESTED:** `/dev/irqf/ledger`, admission before attach, refusal, release on descriptor close, runs as uid 1000 (I2). Not persisted (L-26) |
| 11 | HAM or alternative operational? | **HAM: BLOCKED** (absent from the image; nothing claimed). **Alternative `irqf-guard`: operational**, with crash and hang detection, evidence classification, latching (S3, H1, H2). The guard itself is unsupervised (L-35) |
| 12 | Measured timing consistent with the design? | **Yes.** Predicted T_contain ≈ K × L_t ≈ 8 × 0.8 ms ≈ 6.4 ms; measured 6.41–6.44 ms. Detection margin 8 × 0.97 ms < 20 ms. The sporadic default violated this under load (D13) and was replaced |
| 13 | Final binaries match audited source? | **Yes** for build 25: built on the target from the synced source whose SHA-256 manifest is printed in `native_build_25_deploy.txt`; deployed sha256 equals build output (see the RC1 release `MANIFEST`) |
| 14 | Tests on actual hardware? | All of R1–R3, S1, S1L, S2–S4, H1, H2, I2, U1, C1, V1, TM and T1 ran on the physical Pi 4 / BCM2711. Interrupts were real (PL011 vector 153); UART traffic used **internal loopback**; storms were **synthetic** (the source was forced on) |
| 15 | What remains incomplete? | 8.0.5 testing; io-char/termios; external pins and real line faults; reboot survival; kernel interrupt latency measurement; HAM; guard self-supervision; ledger persistence; sanitizer proof; host-side build; full reading of books B3–B6 (only selected pages; B6 file is an excerpt) |
### RC1 release package

- **Windows:** `release/IRQ-Fence-RC1/` (168 files: `src/`, `bin/`, `docs/`, `evidence/`, `BUILD_INFO.txt`, `MANIFEST.sha256`, `RELEASE_NOTES.md`) and `release/IRQ-Fence-RC1.zip`. The ZIP is 856,378 bytes, sha256 `412679176c100034a7ef60dc1774d244309f49fc0630a9b2dbfdb77e1da6d406`, with portable `/` entry names.
- **Verified on Windows:** listed (168 entries), extracted to a scratch folder, 167/167 manifest hashes OK.
- **Pi:** `/data/IRQ-Fence/release/RC1/` (new directory). Same ZIP sha256; `unzip` rc 0; `sha256sum -c` 167 OK, 0 failed; all 7 packaged binaries are byte-identical to the deployed `/data/IRQ-Fence/bin` (`evidence/rc1/RC1_release_on_pi_verification.txt`).
- A first ZIP attempt used `\` entry separators (a quirk of .NET Framework's `ZipFile`), which would give wrong paths on QNX. It was kept outside the repository (session scratchpad) and replaced before any copy to the Pi.