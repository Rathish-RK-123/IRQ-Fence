# IRQ-Fence — One-Day Implementation Plan

Goal: a working prototype on the Raspberry Pi 4 that demonstrates T1 (bounded passes) and T2 (quarantine → latch), with recovery, a heartbeat and persistent diagnostics, plus a reproducible test log. Production features from the proposal that do not fit in one day are listed as deferred, not dropped.

## Step 0: unblock (you need to do these; I cannot)

| # | Action | Why |
|---|---|---|
| 0.1 | Install **QNX SDP 8.0.5** through QNX Software Center (myQNX licence login), including the **aarch64le target** and the **Raspberry Pi 4 BSP** | Without `qcc` there is no Q1 and no driver |
| 0.2 | In PowerShell, run `& "<SDP>\qnxsdp-env.bat"` (or `.ps1` if provided) and confirm `qcc -V` | Gives the exact variant names for 8.0.5 |
| 0.3 | Create the SSH key `$HOME\.ssh\irqfence_qnx` (needs the user's approval) and append its public half to `~qnxuser/.ssh/authorized_keys` on the Pi (<PI_OLD_ADDRESS> at the time; now <PI_ADDRESS>, `build/pi_target.conf`) | The key file does not exist on this PC |
| 0.4 | Bring the Pi back on the hotspot. Note: both `Wi-Fi` (<WIFI_ADDRESS>) and the hotspot adapter (<HOTSPOT_HOST>) are on <HOTSPOT_SUBNET>, which is a likely routing conflict | The Pi is unreachable now |
| 0.5 | Optional: supply `irqfence-final.zip` if you have it | It would save the core rewrite (roughly 2–3 h) |

## Step 1: read-only target survey (≈15 min, SSH; no changes)
```sh
uname -a; pidin info; pidin irqs; pidin -p devc arg; ls /proc/boot; which ham; df; ls -l /dev/ser*
```
Decide the governed device using `TECHNICAL_FEASIBILITY.md` §4.

## Step 2: `libirqf` C11 core + tests (≈3 h)
`core/irqf.{h,c}`, `core/latch_codec.{h,c}`, `core/seqlock.h`, `ledger/ledger_core.{h,c}`, `tests/`.
Build the tests with `qcc` for aarch64 and run them on the Pi (no Windows compiler is installed). Save the output to `evidence/core_tests.txt`.

## Step 3: PL011 governed driver `devc-irqf` (≈4 h)
1. Inspect the BSP's PL011 io-char driver source and the libio-char headers in the SDP.
2. Copy that driver as the base. Add `hw_pl011.c` with the `apply_imsc()` gate, and an `IRQF_TEST` skip-ICR fault.
3. Handler thread: G4 attach order, pulse loop, token/phase/clean timers, `irqf_irq_begin/end` actions, phase byte.
4. Control resmgr `/dev/irqf/ser9` for status and RESET. Telemetry seqlock shm, latch shm + disk mirror.
5. Internal loopback (LBE) on an unused PL011. Use `SCHED_SPORADIC` + runmask.
6. Build with `-Wall -Wextra` (gate Q1). Save the compiler output to `evidence/q1_build.txt`.

## Step 4: guard + heartbeat (≈1 h)
`irqf-guard`: spawn, `waitpid`, respawn, crash timing. Use a HAM heartbeat if `ham` is present; otherwise a shm heartbeat checked by the guard, labelled as a substitute.

## Step 5: deployment (only after approval)
I will show the exact `scp`/`ssh` commands first. Binaries go to a new directory (e.g. `/tmp/irqf` or `~/irqf`). Nothing in `/proc/boot` is replaced, no existing driver is stopped, and there is no `io-sock` restart and no reboot.

## Step 6: demonstration runs and evidence (≈2 h)
| Demo | Proposal gate | Evidence file |
|---|---|---|
| Normal loopback echo through `/dev/serN` | E4 (reduced) | `evidence/e4_loopback.txt` |
| Flood storm: passes per 10 ms ≤ bound, handler CPU capped | T1 / E2 | `evidence/e2_storm.txt` |
| Stuck-source injection → QUARANTINED → probe → LATCHED after 5 | T2 / E1 | `evidence/e1_stuck.txt` |
| Operator RESET → PROBING → ARMED | §3 | same |
| `kill -SEGV` in SERVICE ×3 → LATCHED; in IDLE ×5 → ARMED | E6 / I1 | `evidence/e6_crash.txt` |
| Hang injection → heartbeat miss → kill → respawn | E7 | `evidence/e7_hang.txt` |
| Driver restart reloads LATCHED from the mirror | E10 (partial, no reboot) | `evidence/e10_partial.txt` |
| c_max, c_o high-water marks | E3 | `evidence/e3_measure.txt` |

## Deferred (stated as open in the demo)
The full ledger resmgr process (E8), the non-root uid and ability locking (E11), secpol, the 10⁵-period sporadic deadline test (E5), the reboot persistence test (E10), and the 10-minute 115 200 baud overrun soak (E2 full).

## Critical path
Step 0 → Step 1 (the IRQ-line decision) → Step 3. Step 2 can start as soon as `qcc` works, even before the Pi is reachable.
