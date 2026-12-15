# IRQ-Fence: video demonstration guide (2 min 45 s)

> **Framework branch note (feature/qnx-native-independent):** this document describes RC2 (build 29) as released on `main`. On this branch the Raspberry Pi/PL011 files moved to `adapters/rpi4_pl011/` (`uart/` → adapter, `qnx/irqf_drv.c` → adapter, `tests/hw/` → `adapters/rpi4_pl011/tests/hw/`, `tools/irqf-demo.sh` → `adapters/rpi4_pl011/demo/`, `build/build_native.sh` → `adapters/rpi4_pl011/build/build_rpi4_legacy.sh`). Full path map: `docs/PLATFORM_INDEPENDENCE_AUDIT.md` section 4. Build-29 binaries are byte-reproducible only from `main`.

**Rule for this video:** every number and output line shown or spoken comes from the final recorded run on the Raspberry Pi (`evidence/demo/final/D01…D11`, 2026-12-15). Nothing is mocked up.
- When you record live, show what your run prints. Storm timings vary by tens of microseconds between runs; say "about 6.3 milliseconds", not a fixed value.
- Any cut or speed-up must be captioned on screen.

| Segment | Time | Length |
|---|---|---|
| 1. Team introduction | 0:00–0:15 | 15 s |
| 2. Problem statement | 0:15–0:45 | 30 s |
| 3. IRQ-Fence solution and architecture | 0:45–1:45 | 60 s |
| 4. Live Raspberry Pi terminal demonstration | 1:45–2:45 | 60 s |

---

## Before recording (not in the video)

1. **Power and network.** Pi powered on and joined to the Windows hotspot. Check `build/pi_target.conf`: the address is `<PI_ADDRESS>` and can change after a power loss.
2. **Terminal.** Windows Terminal at font size 16 or larger, about 120 × 32 characters, dark theme.
3. **Clean, warm start.** Log in once and leave the menu, so the menu appears instantly during recording:
   ```
   ssh -t -i $HOME\.ssh\irqfence_qnx -o IdentitiesOnly=yes -o MACs=hmac-sha2-512 qnxuser@<PI_ADDRESS>
   cd ~/irqf && sh tools/irqf-demo.sh 0
   ```
   Expect `>> option 0 result: PASS (rc 0) clean`.
4. **Pre-run option 9.** It takes about 112 s (D10), too long for the 60 s segment. Run `sh tools/irqf-demo.sh 9 | tee /tmp/reg_for_video.txt` before recording; the video shows its real check list (step 4.6).
5. **Recorder.** OBS Studio, or Windows Game Bar (Win + Alt + R), capturing only the terminal window. Slides for segments 1–3: one title slide, one problem slide, and `docs/ARCHITECTURE_DIAGRAM.svg` full screen.

---

## 1. Team introduction (0:00–0:15)
**Screen:** title slide, "IRQ-Fence: interrupt-storm containment for QNX 8.0", with team member names and roles.

**Narration (about 35 words):**
> "Hi, we are *[team name]*: *[name, role]*, *[name, role]*. Our project is IRQ-Fence: containing interrupt storms in a QNX driver, with persistent fault records, running on a real Raspberry Pi 4."

*(Fill in the bracketed names; nothing else on this slide.)*

## 2. Problem statement (0:15–0:45)
**Screen:** problem slide with three bullets: storm → CPU starvation; restart → same storm again; no record of why.

**Narration (about 75 words):**
> "A faulty device can raise interrupts faster than its driver can service them: an interrupt storm. On a real-time system that steals CPU time from everything with lower priority, and deadlines are missed. Restarting the driver doesn't help: it attaches to the same faulty line and the storm starts again. Usually nothing records why the device was shut off. We wanted a driver that bounds the damage, isolates the device, and remembers the fault."

## 3. Solution and architecture (0:45–1:45)
**Screen:** `docs/ARCHITECTURE_DIAGRAM.svg`, full screen. Point to each block as it is named.

**Narration (about 150 words):**
> "IRQ-Fence is a QNX user-space driver with a supervision chain.
> One handler thread owns the UART registers. Every service pass needs a token from a token bucket: refill every 250 microseconds, burst of four. Without a token the interrupt stays masked and is held. So a storm can only ever cost a bounded amount of CPU.
> The policy is a pure C state machine. Too many holds counts as a strike: the line is masked, the device's interrupt sources are switched off, and after an exponential back-off the device is probed. Five strikes latch the line.
> The latch is written as a CRC-protected record, twice in shared memory and fsync'd to disk. A restarted driver that finds it starts latched. Only an operator reset with a clean probe re-arms it.
> A guard classifies driver crashes during servicing as device evidence, and a supervisor restarts a dead guard.
> It runs on QNX 8.0.0, on the Pi's PL011 UART2, interrupt vector 153, in internal loopback."

## 4. Live Raspberry Pi demonstration (1:45–2:45)
Type exactly the commands below. The durations are measured on the Pi (`STEP=… DURATION_S=` lines in D01–D11).

| t | You type | Genuine output to point at (from the final run) | Real duration |
|---|---|---|---|
| 1:45 | `uname -a` | `QNX qnxpi 8.0.0 2026/06/05-16:21:14EDT RaspberryPi4B aarch64le` (D01) | instant |
| 1:48 | `cd ~/irqf && sh tools/irqf-demo.sh` | Preflight (build-29 binary hashes, `console UART (vector 0x7d, never touched)`, `vector 153 (0x99) owners now: 0`), then the menu `1. Start IRQ-Fence service and guard … 0. Exit` | ~1 s |
| 1:51 | `1` | `irqf-supervisor: [RUNNING] guard started` · `PL011 loopback self-test ok: 1 byte in 84.6 us` · `state=ARMED` · `0x99 … -NX--` · `>> option 1 result: PASS (rc 0)` (D02) | 4 s |
| 1:57 | `3` | The on-screen notice `It is NOT a physical/external interrupt storm`. Five `trace:` lines, ending `trace: LATCHED: contained (mask+source off) 6.367 ms after first IRQ … (irqs=153 passes=148 holds=40)`, then `mirror …storm.rec: magic ok … latched=1 reason=1(defer-limit) strikes=5` and `UART2 interrupt mask after the run: … = 0x00000000` (D05) | 6 s (+2 s to stop the service from step 1) |
| 2:07 | `4` | Live snapshots: `state=QUARANTINED strikes=1 … holds=8` → … → `state=LATCHED strikes=5 … holds=40`. `irqs/s=150.0 passes/s=145.0 holds/s=40.0`, bucket bound `804 passes … observed 29`. Token timeline: `evt 6 … tokens=0` → `evt 8 … state=DEFERRED holds=1 tokens=0` → `evt 9 … T state=ARMED tokens=1` (D06) | 5 s |
| 2:14 | `6` | 6a: `-> LATCHED strikes=5`, restart from disk `-> LATCHED`, `operator RESET: SIGHUP`, `-> PROBING` → `-> ARMED`. 6b: `device-evidence crashes = 3 -> LATCHED`, IMSC `0x00000000`. 6c: `[RECOVERING] … PROCESS evidence`, `start #2`, `final state=STOPPED … rc=0`. Then `>> option 6 result: PASS (rc 0) 6a, 6b and 6c passed` (D08) | 21 s; caption "1.5× speed" if sped up |
| 2:31 | `7` | `mirror …crash.rec: … latched=1 reason=5(crashes) crashes=3` and `…storm.rec: … latched=1 reason=1(defer-limit) strikes=5` (D09 and D07) | 3 s |
| 2:35 | `0` | `>> option 0 result: PASS (rc 0) clean`, `vector 153 owners: 0` (D11) | 1 s |
| 2:37 | the regression-results command (A) below | Nine `ok` lines (`unit tests: 0 failed`, `S1 storms latched (3 trials)`, `S2 latch survives restart, RESET`, `S3 guard: 3 crashes -> LATCHED`, `S4 corrupt record -> LATCHED`, `C1 client data path bulk identical`, …) and `>> option 9 result: PASS (rc 0)`. Caption: "regression suite run before recording, 112 s" (D10) | instant |

Command (A), typed exactly:
```
grep -E '^   (ok|FAIL) |option 9 result' /tmp/reg_for_video.txt
```

Option 3 first stops the demo service that option 1 started, because the storm needs vector 153. It prints the service's orderly stop (`final state=STOPPED … rc=0`) before the storm.

**Narration for segment 4 (about 140 words; pace it to the screen):**
> "This is the real Pi: QNX 8.0.0 on a Raspberry Pi 4. The console's interrupt is never touched; vector 153 is free.
> Option 1 starts the supervisor, guard and driver; the UART passes its loopback self-test and the line is armed.
> Option 3 injects a synthetic storm. The test build never clears the UART's interrupt causes, so the hardware really keeps interrupting. The fault is injected; it is not a physical storm. Each episode is contained in about 6.3 milliseconds, and the fifth strike latches the line. The record is on disk and the UART's interrupt mask is zero.
> Option 4 shows it live: holds where no token was available, then quarantines, then latched.
> Option 6: restarted from disk it comes back latched, and only an operator reset re-arms it. Three crashes latch it too, and a killed guard is recovered.
> The full regression suite passes."

**Do not say (not demonstrated):**
- external UART wiring or a physical storm;
- that a reboot preserves the latch;
- QNX 8.0.5;
- "native io-char driver" (the client path is a resource manager or a pty bridge);
- kernel interrupt-entry latency (the 6.3 ms is measured from the first interrupt *pulse received by the driver*, in user space).

## Recording sequence (checklist)
1. Record segments 1–3 as slides with the narration (90 s).
2. Start terminal capture. Run the demo steps exactly as in the table, without retyping or retrying. If a step prints FAIL or BLOCKED, keep it and explain it rather than re-recording until it passes.
3. Stop capture and confirm `>> option 0 result: PASS` and `vector 153 owners: 0`.
4. Edit. Trim only typing pauses. Caption any speed-up and the pre-run option 9.
5. Keep the raw recording alongside `evidence/demo/final/`.

## Evidence map

| Video moment | Evidence file |
|---|---|
| QNX version, Pi identification | `evidence/demo/final/D01_qnx_version_and_pi_identification.txt` |
| Startup | `D02_option1_irqfence_startup.txt` |
| Telemetry of the running service | `D03_option4_telemetry_service_running.txt` |
| Normal loopback (not in the 60 s cut; optional) | `D04_option2_normal_uart_loopback.txt` |
| Synthetic storm | `D05_option3_synthetic_storm_injection.txt` |
| Token bucket, live telemetry | `D06_option4_token_bucket_live_storm.txt` |
| Fault detection, quarantine status | `D07_option5_fault_detection_quarantine.txt` |
| Recovery and latching | `D08_option6_recovery_and_fault_latching.txt` |
| Persistent records | `D09_option7_persistent_fault_records.txt` |
| Regression results | `D10_option9_regression_suites.txt` |
| Exit, resources released | `D11_option0_exit_and_resource_check.txt` |
