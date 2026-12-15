# Supervision and recovery (RC1)

## 1. HAM: BLOCKED (not claimed)

The target image (QNX 8.0.0, Pi 4) has no `ham` binary, no `libham`, and no `<ha/ham.h>` header (`evidence/rc1/headers_rc1_apis.txt`, `P0_P1_readonly_target_inspection.txt`). Installing HAM would mean changing the OS image, which needs approval and was not done. **No HAM entity, condition, action or registration exists in IRQ-Fence**, and none is claimed.

## 2. Selected alternative: `irqf-guard` (implemented, QNX_TESTED, REAL_HARDWARE_INTERRUPT_VERIFIED)

`irqf-guard` is a parent supervisor that spawns `devc-irqf` and watches it through `waitpid(WNOHANG)` every 20 ms. It also reads the driver's shared region:

- `phase` (`_Atomic uint8_t`, release/acquire): 1 STARTING, 2 IDLE, 3 SERVICE (touching the device), 4 RESET;
- `heartbeat` (`_Atomic uint64_t` at offset 72, static-asserted): incremented once per main-loop pulse, the one place that proves the loop progresses (BOOK_KNOWLEDGE K35).

| Event | Guard action | Device evidence? | Verified |
|---|---|---|---|
| Driver dies by signal in SERVICE | Count a crash, record reason 5; restart | **Yes** | S3: 3 crashes → LATCHED, IMSC 0 |
| Driver dies in IDLE/STARTING | Restart, not counted against the device | No | H2 |
| No heartbeat for `-w` ms in SERVICE | SIGABRT (the driver's handler quiesces IMSC) → crash in SERVICE | **Yes** | H1: detected after 1007 ms, ×3 → LATCHED, IMSC 0 |
| No heartbeat while IDLE (e.g. SIGSTOP) | SIGABRT; if ignored, SIGKILL after 200 ms; restart | No (no false latch) | H2: killed, restarted, no record written |
| Clean exit (status 0) | Not restarted | — | S3/H1 |
| Restart limit `-r` reached | Prints "restart limit … giving up", exit 3 | — | code + V |
| SIGTERM to guard | Forwarded to the driver | — | D-series |

The crash threshold comes from `irqf_cfg_defaults().crash_limit` (3), shared with the FSM, so the guard and driver cannot disagree.

## 3. Persistent latch and recovery

- **Two copies:** the shm region `/irqf.<name>` (survives driver restart) and a file mirror `/data/IRQ-Fence/var/*.rec` (survives the shm being deleted, and is designed to survive reboot; reboot itself was not tested because it needs approval). Each record carries magic, version and CRC-16/CCITT-FALSE. A corrupt record starts the driver LATCHED with reason 6 (S4).
- **Restart while latched:** S2 deleted the shm, so the mirror alone restored LATCHED.
- **Operator RESET:** SIGHUP to the driver leads to PROBING, and a clean 100 ms probe returns it to ARMED, clearing strikes and crashes (S2 trace: +1066.7 ms PROBING, +1129.8 ms ARMED).
- **Automatic recovery:** the backoff probe returns a transient storm to ARMED. 60 s clean in ARMED clears the counters.

## 4. Known gaps

- **L-25:** SIGKILL (as opposed to SIGABRT or SIGSEGV) cannot run the quiesce handler, so the UART source may stay enabled until the restarted driver's start-up quiesce. The guard prints this warning. Mitigation: the next start attaches masked (NO_UNMASK) and switches the source off before reading the record.
- **Guard death:** if `irqf-guard` itself dies, nothing restarts it. Without HAM, a boot-script respawn would be needed, which changes boot configuration and was not done.
- **Ledger state is not persisted** (L-26). After `irqf-ledgerd` restarts, drivers must re-admit.
