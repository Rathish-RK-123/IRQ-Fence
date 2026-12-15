# API Reference

> **Framework branch note (feature/qnx-native-independent):** this document describes RC2 (build 29) as released on `main`. On this branch the Raspberry Pi/PL011 files moved to `adapters/rpi4_pl011/` (`uart/` → adapter, `qnx/irqf_drv.c` → adapter, `tests/hw/` → `adapters/rpi4_pl011/tests/hw/`, `tools/irqf-demo.sh` → `adapters/rpi4_pl011/demo/`, `build/build_native.sh` → `adapters/rpi4_pl011/build/build_rpi4_legacy.sh`). Full path map: `docs/PLATFORM_INDEPENDENCE_AUDIT.md` section 4. Build-29 binaries are byte-reproducible only from `main`.

## 1. Portable core (C11)

### `core/irqf_bucket.h`
| Function | Contract |
|---|---|
| `bool irqf_bucket_init(b, tau_ns, burst, now)` | false if tau or burst is 0; starts full |
| `bool irqf_bucket_take(b, now)` | One token or false. Credits only whole τ periods; a backwards clock credits nothing |
| `uint64_t irqf_bucket_next_token(b, now)` | now if a token is available, else epoch + τ |
| `void irqf_bucket_reset(b, now)` | full, epoch = now |

Guarantee: grants in any window D ≤ burst + ⌊D/τ⌋ + 1.

### `core/irqf_fsm.h`
Configuration (`irqf_cfg_default`):
- τ = 250 µs, B = 4;
- `k_defer` = 8 holds within `hold_window_ns` = 20 ms (DD-04r);
- `stuck_limit` = 16;
- backoff 100 ms doubling to 5 s; probe trial 100 ms; clean 60 s;
- `max_strikes` = 5, `crash_limit` = 3.

| Function | Event | Possible actions |
|---|---|---|
| `irqf_fsm_start(f, cfg, now, strikes, crashes, latched)` | start-up after G4 | SOURCE_ON + UNMASK, or nothing (LATCHED) [+ SAVE if latched by crash count] |
| `irqf_fsm_on_irq(f, now)` | interrupt pulse (the kernel masked the line) | SERVICE, or ARM (hold), or SOURCE_OFF + SAVE + ARM (quarantine) |
| `irqf_fsm_on_serviced(f, now, r)` | HAL result | UNMASK [+ARM probe end], or quarantine actions |
| `irqf_fsm_on_timer(f, now)` | one-shot timer pulse | SERVICE / ARM / PROBE / none |
| `irqf_fsm_on_probe(f, now, ok)` | probe+reset result | SOURCE_ON + UNMASK + ARM [+LATCH_CLR], or quarantine |
| `irqf_fsm_on_sentinel(f, now)` | 50 ms tick | MASK + SERVICE, [SAVE on clean] |
| `irqf_fsm_on_reset(f, now)` | operator reset (SIGHUP) | PROBE if LATCHED |
| `irqf_fsm_on_stop(f, now)` | stop | SOURCE_OFF + DETACH [+DISARM] |
| `irqf_budget_check(cfg, window, c, c_o, budget, &demand)` | start-up | — |

Reasons:

| Code | Reason |
|---|---|
| 0 | NONE |
| 1 | DEFER_LIMIT |
| 2 | STUCK |
| 3 | HAL_ERROR |
| 4 | PROBE_FAILED |
| 5 | CRASHES |
| 6 | RECORD_CORRUPT |
| 7 | OPERATOR |

States: 0 ARMED, 1 DEFERRED, 2 QUARANTINED, 3 PROBING, 4 LATCHED, 5 STOPPING.

### `telemetry/irqf_record.h`
- Functions: `irqf_crc16`, `irqf_rec_save`, `irqf_rec_load`, `irqf_rec_blank`, `irqf_rec_valid`, `irqf_phase_is_device_evidence`.
- Phases: NONE, START, IDLE, SERVICE (3), RESET, STOPPED. Only SERVICE and RESET are device evidence.

### `telemetry/irqf_mirror.h`
- `irqf_mirror_save(path, rec)`: tmp → fsync → rename → fsync(dir).
- `irqf_mirror_read(path, rec)` → `IRQF_MIRROR_ABSENT` (ENOENT only) | `IRQF_MIRROR_OK` | `IRQF_MIRROR_CORRUPT` (anything else: unreadable, short, bad magic/version/CRC).
- `irqf_mirror_load` = (`read` == OK).

### `telemetry/irqf_tele.h`
`irqf_tele_init/write/read`: single writer, many readers, 104-byte block, even sequence = stable. The payload is 12 `_Atomic uint64_t` words accessed relaxed, so concurrent reads are race-free in C11 (DD-23).

### `ledger/irqf_ledger.h`
- `irqf_ledger_init(l, ncpu, cap_ppm)`
- `irqf_ledger_admit(l, cpu, class, cost_ns, tau_ns, tau_max_ns)` → id or 0
- `irqf_ledger_release(l, id)`
- `irqf_ledger_util_ppm`
- `irqf_ledger_get`

### `ledger/irqf_ledger_proto.h` (E8)
- `irqf_proto_exec(l, client, line, len)` → 0 \| EINVAL \| EBUSY (refused, nothing changed) \| ENOSPC (more than 8 per descriptor) \| ENOENT (id not owned).
- `irqf_proto_client_close` releases everything the descriptor owns.
- `irqf_proto_render` writes the last result plus the table.

### `uart/pl011.h`
| Function | Contract |
|---|---|
| `pl011_quiesce_regs(regs)` | async-signal-safe single store IMSC = 0 (crash handler, DD-26) |
| `pl011_bind(p, regs)` | regs = mapped base of one 0x200-byte BCM2711 PL011 block (`PL011_BLOCK_LEN`) |
| `pl011_probe(p)` | In-block plausibility: FR reserved bits (> 0x1FF), IFLS > 0xFFF and IMSC reserved bits all zero, and no 0xFFFFFFFF. **No PrimeCell-ID read** (it faults on BCM2711, DD-15) |
| `pl011_apply_imsc` | the sole IMSC writer (I3) |
| `pl011_source_off/on` | — |
| `pl011_setup(ibrd, fbrd, loopback)` | preserves IFLS bits 6–11 (DD-16); returns false unless CR and IBRD read back |
| `pl011_put` | — |
| `pl011_service` | → PRODUCTIVE \| IDLE \| HAL_ERROR (MIS 0xFFFFFFFF or reserved bits); drains ≤ 32 RX bytes per pass |

## 2. QNX calls used, verified against the installed QNX 8.0 headers

Authority tier 2: `/usr/include` on the target (`evidence/pi/recon_2_headers_toolchain.txt`, `headers_events_io.txt`, `headers_timer_precise.txt`). Every call also compiled with `-Werror` and executed in the R/S tests.

| Call / macro | Header fact | Exercised in |
|---|---|---|
| `InterruptAttachEvent(int, const struct sigevent *, unsigned)` | present | R1–S4 |
| `_NTO_INTR_FLAGS_EXCLUSIVE` 0x20, `TRK_MSK` 0x8, `NO_UNMASK` 0x2 | present; `pidin irqs` shows `-NX--` | R1 |
| `InterruptAttachEventPriority(intr, event, prio, flags)` | **present** in 8.0, but not used (attach priority comes from the pulse) | — |
| `InterruptMask/InterruptUnmask(int intr, int id)` | present | all |
| `ThreadCtl(_NTO_TCTL_IO, 0)` (14); `_NTO_TCTL_RUNMASK` (4); `_NTO_TCTL_IO_LEVEL` (19) exists | present | all (IO) |
| `ChannelCreate(_NTO_CHF_PRIVATE 0x1000 \| _NTO_CHF_FIXED_PRIORITY 0x1)` | present | all |
| `MsgRegisterEvent` | present; registration is not required for these kernel and timer events (they were delivered unregistered in every run) | — |
| `timer_create(CLOCK_MONOTONIC)`, `timer_settime(TIMER_ABSTIME \| TIMER_PRECISE)` | `TIMER_PRECISE` 0x20000000 present; accepted; no measured effect (L-15) | S1 |
| `mmap_device_memory(void *, size_t, int, int, _Uint64t)`, `PROT_NOCACHE` | present; mapping must be page-aligned (base & ~0xFFF + offset) | all |
| `procmgr_ability`: SPAWN 21, FORK 22, PATHSPACE 5 with `PROCMGR_ADN_ROOT \| PROCMGR_AOP_DENY \| PROCMGR_AOP_LOCK` | IDs present | all |
| `SCHED_SPORADIC`, `sched_ss_low_priority/max_repl/repl_period/init_budget` | present; the policy was accepted | all |
| `shm_open`, `mmap`, `posix_spawn`, `waitpid` | POSIX | all, S3 |

## 3. Command line

```
devc-irqf -b <hex base> -i <vector> [-U] [-L] [-g n] [-x] [-K n] [-F] [-d s] [-t us] [-B n] [-C cpu] [-p prio] [-n shm] [-m mirror] [-l ledger_path] [-c cost_ns]
          (-x and -K exist only in the IRQF_TEST build devc-irqf-test)
irqf-guard [-n shm] [-m mirror] [-r max_restarts] -- /data/IRQ-Fence/bin/devc-irqf <args>
irqf-ledgerd [-p /dev/irqf/ledger] [-c cap_ppm=200000] [-n ncpu] [-m mode=600]
irqf-test-core            # self-contained test suite (no privilege, no hardware)
pl011-peek <base> <off>…  # read-only in-block register dump (never DR, never > 0x1FC)
```

Verified invocation on the Pi: `sudo -n /data/IRQ-Fence/bin/devc-irqf -b fe201400 -i 153 -L [-g 8] -d 10`.

Signals to `devc-irqf`:
- SIGTERM / SIGINT: orderly stop (source off, detach).
- SIGHUP: operator RESET of a LATCHED line. Clears strikes and crashes, and rewrites the record.

At exit the driver prints:
- the final counters, and `last_reason`, `crashes` and `precise_timer`;
- the E3 measurements;
- the transition trace;
- after a quarantine, the containment vs persistence timing and the first-episode event timeline.

## 4. Ledger protocol (`/dev/irqf/ledger`)

One command per `write()`; the write fails with the errno if the command is rejected:

```
admit <cpu> <A|B|C> <cost_ns> <tau_ns> <tau_max_ns>      e.g.  admit 1 A 40000 250000 250000
release <id>                                              only the descriptor that admitted it
```

- `read()` returns `last: <result>`, then one `cpuN util_ppm=… cap_ppm=…` line per CPU, then one `id=…` line per admission.
- Closing the descriptor, including through the death of the client, releases its admissions.
- `devc-irqf -l /dev/irqf/ledger [-c 40000] [-C cpu]` admits `admit <cpu> A <cost> <tau> <tau>` before attaching, and does not start if refused.
## 5. RC1 additions (build 25)

### `devc-irqf` options (complete list; numbers are range-checked, invalid values exit 2)

| Option | Meaning | Range / rule |
|---|---|---|
| `-b hex` | PL011 base (physical) | required |
| `-i n` | Interrupt vector | 0..4095 |
| `-U` / `-L` | Use the real line / internal loopback | — |
| `-g n` | Legitimate traffic generator: n bytes every 50 ms | 0..32 |
| `-x` | (test build) synthetic stuck source | `devc-irqf-test` only |
| `-d s` | Run for s seconds (0 = forever) | 0..86400 |
| `-t us` | Token period tau | 1..1,000,000 |
| `-B n` | Burst | 1..64 |
| `-C cpu` | Pin the IST to one CPU | 0..ncpu−1 |
| `-p prio` | IST priority | 1..254 (default 20) |
| `-S low` | Opt in to SCHED_SPORADIC (2 ms per 10 ms) | 11..prio−1 |
| `-F` | Force FIFO (default anyway; kept for compatibility) | — |
| `-n name` / `-m path` | shm record name / file mirror | — |
| `-c ns` | Declared per-pass cost for ledger admission | 1..1e10 |
| `-l path` | Admit through the ledger before attach | requires `-C` |
| `-s path` | Serve the client data path (e.g. `/dev/ser9`) | requires `-L` |
| `-u uid:gid` | Drop to this identity after attach | both > 0 |
| `-T` | Tick timers (no TIMER_PRECISE) | — |
| `-K n` / `-H n` | (test build) crash / hang on the n-th SERVICE pass | 1..1e6 |

Signals: SIGHUP gives operator RESET (LATCHED → PROBING); SIGTERM/SIGINT stop cleanly.

### `/dev/ser9` (option `-s`)

`open` O_RDWR, mode 0600, owner root. `read`: returns the bytes available; blocks if none (up to 8 waiters), or EAGAIN with O_NONBLOCK; EIO when LATCHED. `write`: short writes allowed; EAGAIN when the TX ring is full; EIO when LATCHED. A blocked read is interrupted by a signal (EINTR). Rings are 4096 bytes each.

### `irqf-guard`

`irqf-guard [-n shm] [-m mirror] [-r max_restarts] [-w hang_ms] -- driver args…`. `-w` is 0 (off) or ≥ 200 (default 1000). Exit 3 when the restart limit is reached.

### `irqf-ledgerd`

`irqf-ledgerd [-p path] [-c cap_ppm] [-n ncpu] [-m mode] [-u uid:gid]`. Defaults: `/dev/irqf/ledger`, cap 200000 ppm (20 % per CPU), all online CPUs, mode 0600. `-u` drops to that identity after the node is attached.

### `irqf-timing`

`irqf-timing [n] [us]`: reads ClockPeriod (never sets it), measures n one-shot timers of `us` µs with and without TIMER_PRECISE, plus `clock_nanosleep` oversleep. Reports min/mean/p50/p99/max.

### `uart/irqf_ring.h`

`irqf_ring_init`, `irqf_ring_put` (producer; release on head), `irqf_ring_get` (consumer; release on tail), `irqf_ring_count`. Single producer and single consumer only.
## 6. RC2 additions (build 29)

### `devc-irqf` new option
- `-P namefile`: pty bridge (requires `-L`; excludes `-s`). The driver opens a pty pair from the system devc-pty, writes the slave name (for example `/dev/ttyp1`) to `namefile`, holds the slave open in raw 115200 8N1, and maps termios changes to the PL011 (IOCHAR_INTEGRATION.md). Counters at exit: `pty bridge: in= out= held= dropped_latched= cfg_requests= cfg_rejected= cfg_applied= cfg_failed=`.
- At start in loopback (`-L`): a one-byte self-test (`PL011 loopback self-test ok: 1 byte in N us`); failure exits with a D14 message.
- At exit: `stat <series> n= min= mean= p50= p95= p99= max= us` lines (REAL_TIME_PERFORMANCE_RC2 §1).

### `irqf-guard` new option
- `-S shm`: map an existing supervisor region and publish `guard_pid`, `driver_pid` and `guard_hb`. Normally inserted by `irqf-supervisor`.
- `-r` is now strict 0..1000 and `-w` ≤ 600000 ms (exit 2 otherwise).

### `irqf-supervisor`
`irqf-supervisor [-n shm] [-r max_failures] [-W window_s] [-w hang_ms] -- irqf-guard args...` and `irqf-supervisor -q [-n shm]`.

| Option | Default | Range | Meaning |
|---|---|---|---|
| `-n` | `/irqf.sup` | shm name | Status region (created by the supervisor) |
| `-r` | 5 | 0..1000 | Guard failures allowed per window before GAVE_UP |
| `-W` | 60 s | 1..86400 | Failure window; a clean full window resets the count and the back-off |
| `-w` | 1000 ms | 200..600000 | Guard heartbeat timeout (→ SIGKILL guard, HANG) |
| `-q` | — | — | Print the region (state, pids, counters); rc 1 if absent |

Exit codes: 0 STOPPED (guard exit 0 or operator SIGTERM); 2 invalid options or guard config error; 3 the guard gave up; 4 GAVE_UP. Back-off: 200 ms doubling to 5 s.

### `irqf-ledgerd` new options
- `-s state_dir|none`: persistence directory (default `/data/IRQ-Fence/var/ledger`, slots `ledger.A` / `ledger.B`); `none` disables persistence.
- `-X boot_id`: **test only**, overrides the boot identity to simulate another boot.
- Replies may now be `ok adopt id=N util_ppm=U` and carry `NOT-PERSISTED` if a save failed.

### `pl011-clkprobe` (diagnostic, root, UART2 only, never while a driver holds vector 153)
- No argument: flush, loopback, send one byte, report `CLOCKED` with the time, or `NOT CLOCKED`; leaves the UART quiesced.
- `strand`: reproduce D14 (32 bytes stranded in the TX FIFO of a disabled UART).

### Library additions
- `ledger/irqf_ledger_store.h`: `irqf_crc32`, `irqf_lstore_encode/decode`, `irqf_lstore_save/load`.
- `supervisor/irqf_sup.h`: `irqf_sup_classify`, `irqf_sup_on_*`, `irqf_sup_restart_due`.
- `core/irqf_stats.h`: `irqf_stats_add`, `irqf_stats_report`.
- `uart/pl011.h`: `pl011_format_encode`, `pl011_format_unpack`, `pl011_set_format`.
