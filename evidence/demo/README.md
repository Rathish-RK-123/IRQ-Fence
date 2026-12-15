# Terminal demo evidence (Raspberry Pi 4B, QNX 8.0.0, RC2 build 29)

All files are raw console output captured over SSH from the target. Each starts with a header naming the command that was run. Failing runs are kept unchanged.

Context:
- The Pi had restarted by itself before this work (BootTime shows Jan 01 1970: no RTC or NTP), so timestamps in these files are boot-relative.
- The build-29 binary hashes are identical before and after every run (V3 check F1).

| File | What | Result |
|---|---|---|
| B1_build_demo_tools.txt | First build of `irqf-tele` (read-only viewer) into `/data/IRQ-Fence/demo/bin` | BUILD_OK |
| B2_build_demo_tools_with_sigdfl.txt | Rebuild: `irqf-tele` (identical hash `35fa3638…`) and the new `irqf-sigdfl` launcher (`c5bc3e06…`) | BUILD_OK |
| T01_option1_start_service.txt | Option 1 | PASS |
| T02_option1_again_option4_option5_with_service.txt | Option 1 when already running, options 4 and 5 with the service running | PASS ×3 |
| T03_option2_loopback.txt | Option 2 (stops the demo service first; generator loopback; 4096 B through the pty identical) | PASS |
| T04_option3_option4_option5_storm.txt | Options 3, 4 (no service) and 5 | PASS ×3 |
| T05_option6_option7_option4b.txt | Options 6 and 7 PASS. **Option 4 FAIL**: a LATCHED `live.rec` from T04 made the driver (correctly) start LATCHED | 2 PASS, 1 FAIL |
| T06_option4_after_record_fix.txt | Option 4 after the fix (the previous record is archived to history first) | PASS |
| T07_sighup_ignored_ab_test.txt | A/B root-cause test: RESET with SIGHUP default (A: works) vs ignored via `nohup` (B) or `trap '' HUP` (C): RESET lost | Finding L-50 |
| V1_validation_run1_under_nohup_3_FAIL.txt | Full validation run 1 | 22 PASS, **3 FAIL** (O6, O9, O8: SIGHUP inherited as ignored) |
| V2_validation_run2_under_nohup_1_FAIL.txt | Run 2 with `irqf-sigdfl` | 25 PASS, **1 FAIL** (O9: demo `grep` without `-e`; S2 itself worked) |
| V3_validation_run3_under_nohup_ALL_PASS.txt | **Final run 3**: every option, menu, negative cases, final-state checks | **26/26 PASS** |

T01 to T06 were run with earlier revisions of `tools/irqf-demo.sh`. V3 was run with the final revision in this addendum.

## V3: what each check exercised

| Check | Exercised | Expected rc | Got |
|---|---|---|---|
| O1 / N1 | Option 1: start the service; then again while it runs (nothing started) | 0 / 0 | 0 / 0 |
| O4a / O5a | Options 4 and 5 with the service running | 0 | 0 |
| O2 | Option 2 loopback (generator, and 4096 B through the pty) | 0 | 0 |
| O3 | Option 3 synthetic storm → LATCHED | 0 | 0 |
| O4b / O5b | Options 4 and 5 without the service (live storm sampled, token timeline) | 0 | 0 |
| O6 | Option 6: 6a restart LATCHED from disk + RESET → ARMED; 6b 3 crashes → LATCHED; 6c guard killed → supervisor recovery | 0 | 0 |
| O7 | Option 7 fault history | 0 | 0 |
| O9 | Option 9: 395 unit tests plus the RC1 hardware regression (9 automatic checks) | 0 | 0 |
| O8 | Option 8 complete demonstration (`1:0 4:0 5:0 2:0 3:0 4:0 6:0 7:0`) | 0 | 0 |
| O0 / O0-check | Option 0 with the service running; vector released, demo shm removed | 0 | 0 |
| M1 | Interactive menu through stdin: 7, invalid `x`, 0 | 0 | 0 |
| N2 | Missing binaries (`IRQF_BIN=/nonexistent`) → BLOCKED | 2 | 2 |
| N3 / N3-untouched | Vector 153 held by a driver the demo did not start → BLOCKED; that driver not signalled | 2 / 0 | 2 / 0 |
| N4 | `sudo` refusing → BLOCKED | 2 | 2 |
| N5 | `run()` timeout: driver asked for 30 s, limit 3 s → SIGTERM to its pid → orderly exit 0 | 0 | 0 |
| N6 | Option 6 from a caller with `trap '' HUP` | 0 | 0 |
| F1 to F5 | Build-29 hashes unchanged; 0x99 released; console 0x7d intact; no IRQ-Fence processes; no demo shm | 0 | 0 |
