# Concurrency and Memory Safety (RC2 Phase 5)

Toolchain: QNX clang 22.1.8 on the target (aarch64, 4× Cortex-A72, a weakly ordered memory model). All claims below refer to the C11 memory model (ISO C11 §5.1.2.4, §7.17) plus the QNX kernel-object semantics that are documented in the installed headers.

## 1. Inventory of shared state

| Object | Writers → readers | Mechanism | Argument | Test |
|---|---|---|---|---|
| Telemetry block (`telemetry/irqf_tele.c`, 104 B in shm) | 1 writer (handler) → N readers in **other processes** | Seqlock built entirely from `_Atomic uint64_t` words | §2 | `test_tele_concurrent`: 1 writer + 3 readers, **518524 snapshots, 0 torn/backwards** (build 29); `test_tele_reinit` |
| RX and TX byte rings (`uart/irqf_ring.c`) | Exactly 1 producer thread → 1 consumer thread per ring | SPSC, acquire/release on free-running u32 indices | §3 | `test_ring_basic` (full/empty/wrap/exactly-one-free); `test_ring_concurrent`: **8388608 bytes, 0 wrong** (build 29); X1–X4 on hardware |
| Supervisor region `/irqf.sup` | guard (hb, pids) → supervisor | `_Atomic` fields; pids published with a release store; heartbeat is relaxed (only *change* is evaluated) | §4 | S5, S6, S10 |
| Driver region (phase byte, heartbeat) | driver → guard | `phase` release store before register access (RC1 DD-26); heartbeat relaxed | RC1 | S2, S3, S4 |
| `cfg_req` (pty → handler) | pty-out thread → handler thread | One `_Atomic uint64_t`: `(generation << 32) \| packed format`, **release** store, then a pulse; the handler does an **acquire** load | §5 | P5–P9: every request APPLIED with matching readback |
| `state` (LATCHED flag for the I/O side) | handler → resmgr and pty threads | `_Atomic int`, relaxed (a stale value only delays the EIO or drop by one call) | — | P12, C1 |
| Counters `n_*` | any → printer at exit | `atomic_fetch_add` relaxed (statistics, no ordering role) | — | X4 accounting closes exactly |
| `pty_wake` semaphore | handler (`sem_post`) → pty-out (`sem_timedwait` 50 ms) | POSIX semaphore; `sem_post` is async-signal-safe and never blocks | §5 | X1–X5 |

**There is no mutex anywhere on the interrupt path.** The handler thread never blocks on a lock held by a lower-priority thread, so priority inversion between IRQ-Fence threads is impossible by construction (B5 p.115, K31). The only blocking calls in the handler are `MsgReceivePulse` and the bounded register polls.

## 2. Seqlock (A1/A4, re-audited)

Writer (single, the handler):
```
s = load(seq, relaxed)            // single writer: no race on its own counter
store(seq, s+1, relaxed)          // odd = writing
fence(release)                    // (W1) seq-odd happens before every data store
store(w[i], …, relaxed) × 12
store(seq, s+2, release)          // (W2) data stores before the even seq
```

Reader (any process):
```
s1 = load(seq, acquire)           // (R1) synchronises with W2 of the write that produced s1
if odd → retry
w[i] = load(w[i], relaxed) × 12
fence(acquire)                    // (R2) data loads before the re-check
s2 = load(seq, relaxed)
accept iff s1 == s2
```

Why it is defensible:
1. **No data race exists at all.** Every shared word is `_Atomic`, so the program has no undefined behaviour even while a reader overlaps a writer. This is the step that the classic `memcpy` seqlock gets wrong. The torn copy is *detected* and discarded, and it is never UB.
2. **Accepting a snapshot implies it is not torn.** If a reader's data load observed a value stored by write k+1, then the fence pair W1 → R2 makes the reader's later load of `seq` see at least s+1 (the odd value of write k+1). So `s2 ≠ s1` and the snapshot is rejected.
3. **Accepting it implies all its words are from the write that published s1.** Via R1 synchronising with W2.
4. **Init is itself a seqlock write.** A4: it keeps counting from the old value, so a reader across a driver restart never mistakes an old even value. `atomic_init` (non-atomic) is not used on shared memory.
5. Lock-freedom of 64-bit atomics is a `_Static_assert` (`ATOMIC_LLONG_LOCK_FREE == 2`), required because readers are in other processes. The layout is pinned by `_Static_assert(sizeof == 104)`.
6. **Liveness:** a writer that dies mid-write leaves `seq` odd; readers give up after `max_tries` (bounded), and the next init repairs it (`s &= ~1`).

Residual limit: `seq` is 32-bit. A reader preempted for exactly 2^31 writes (2^32 increments) could accept a torn snapshot. At the maximum telemetry rate (one write per pass, ≤ 4000/s at tau 250 µs) that takes about 6.2 days of continuous preemption of one reader inside a 12-word copy. This is accepted and documented (L-38).

## 3. SPSC ring

- `head` is written only by the producer and `tail` only by the consumer.
- Producer: `load(tail, acquire)`, then the plain buffer writes, then `store(head, release)`. Consumer: `load(head, acquire)`, then the plain buffer reads, then `store(tail, release)`.
- So every plain byte access *happens before* the conflicting access in the other thread: there is no data race on `buf[]`.
- The indices run freely as `uint32_t` (unsigned wrap is defined). Masking by the power-of-two size (`_Static_assert`) gives the slot. `h - t` is the fill level even across a wrap, the property shown in B5 p.182 for the masked difference (K40).
- Full is `h - t == SIZE`, so there is no "one slot lost" ambiguity: `test_ring_basic` "exactly one free".
- **Failure policy (B5 p.183, K41):**
  - The ring *rejects* what does not fit (`put` returns the count accepted).
  - The producers decide: TX waits (back-pressure), RX drops **and counts**.
  - X4 proves the accounting closes byte-exact under overflow (65536 = 59392 + 2043 + 5 + 4096).
- **One producer and one consumer per ring is an invariant, not a hope.** `-s` (resmgr) and `-P` (pty) are mutually exclusive options. In each mode exactly one thread produces TX and one consumes RX; the handler is the other side of both.

## 4. Process-level concurrency (supervisor, guard, ledgerd)
- `/irqf.sup` is created by the supervisor before spawning the guard and only *mapped* by the guard (`-S`). The guard never creates it, so a stray guard cannot fake a region.
- The supervisor reads `guard_hb` and compares it only for **change** within `-w` ms. Wrap-around is irrelevant.
- Pids published with a release store are read with acquire before `kill()`. A pid that is 0 is never signalled.
- `irqf-ledgerd` is single-threaded (resmgr dispatch plus a timer pulse), so ledger state needs no locking. Its persistence is atomic by `rename` (LEDGER_PERSISTENCE §2.3).
- Ordering of evidence:
  - The driver sets `phase = SERVICE` with a release store **before** touching registers.
  - The guard reads `phase` with acquire after `waitpid`. Process death is a full barrier in practice, as the kernel reclaims the process before `waitpid` returns.

## 5. pty bridge (new in RC2)
- **Configuration word.** A termios change produces one 64-bit atomic word, so the handler can never see a speed from one request with a frame format from another. A second change before the handler runs simply replaces the word (coalescing); the generation in the high bits shows which request was applied (P5–P9 logs `request N`). The pulse is only a doorbell: the word is authoritative.
  - Limitation: if the doorbell pulse cannot be queued, the change is applied only at the next CFG pulse (L-40). Not observed.
- **Wake-up.** The handler calls `sem_post` (never blocks) after putting RX bytes. pty-out also wakes every 50 ms, so a lost or coalesced post costs at most 50 ms of latency and never data.
- **Register ownership (I3).** The pty threads never touch a register. Only the handler programs the PL011, and does so in phase SERVICE, so a crash during reprogramming is device evidence.

## 6. Memory safety
- **No dynamic allocation on the interrupt path.** Rings, telemetry, statistics (`irqf_stats`, CAP 4096 samples) and ledger tables are fixed-size. `qsort` of the statistics runs only at exit.
- **Bounds.** Every ring access is masked; every ledger index is checked against `IRQF_LEDGER_MAX_*`; decoded records are validated field by field (LEDGER_PERSISTENCE §2.2); option parsing is `strtoul` with end-pointer and range checks (G4, G5).
- **Integer overflow.** G1–G3 saturating arithmetic (GOVERNOR_AUDIT_RC2 §1); ledger arithmetic bounded by 10 s (RC1 L-a).
- **Analysis tools actually run (on the target):**

| Tool | Result | Evidence |
|---|---|---|
| `cc --analyze` (clang static analyser), every C source, release and `IRQF_TEST` configurations | First pass: 5 findings (supervisor `gargv` leak, `irqf_timing` `v` leak ×2, driver `e1` null path, 2 dead stores in tests), all fixed. **Final pass over build-29 source: 44 analyses, 0 warnings** | `P5_static_analysis_and_hardening.txt`, `P5_static_analysis_rerun.txt`, `FINAL_static_analysis_build29_source.txt` |
| `scan-build` over the whole native build | 1 remaining finding (the second `irqf_timing` path), since fixed (covered by the final per-file pass) | `P5_static_analysis_rerun.txt` |
| `-fstack-protector-strong` | Full test suite built hardened: **395/395 pass** | `P5_static_analysis_and_hardening.txt` |
| `-Wall -Wextra -Werror` | Every build 26–29 clean | `native_build_2x_deploy.txt` |
| AddressSanitizer / UBSan / TSan | **Not available**: `-fsanitize=address/undefined/thread` unsupported by this target toolchain | P0 file |
| `_FORTIFY_SOURCE` 1/2/3 | **Not usable**: the system header `neutrino_chk.h:1018` uses `__bvap_len`/`__bvap`, which are undeclared under clang 22, so any file including `<sys/neutrino.h>` fails to compile. A toolchain defect, not worked around (L-39) | `P5_static_analysis_rerun.txt` |
| valgrind, clang-tidy | Not installed; deliberately not installed (directive: no large toolchain installs to claim a review) | P0 file |

- **Stress tests substitute for TSan, with stated limits.** The seqlock and ring stress tests run on 4 real cores with a weak memory model. They show the absence of *observed* tearing and corruption in 518524 snapshots and 8 MiB. That is evidence, not proof; the proofs are the happens-before arguments in §2 and §3.

## 7. Harness defects found in RC2 (test-side concurrency and visibility)
- **H1:** `pidin` as qnxuser shows only qnxuser's processes, so RC1-era "stray: 0" checks were blind to root-owned processes. Fixed in every script with `sudo -n pidin` (`P0_trace_tools_and_pidin_visibility.txt`: devc-pty visible 0 as qnxuser, 1 as root).
- **Pipeline subshell:** `ld_start | grep` ran `ld_start` in a subshell and lost the pid variable. Fixed by not piping.
