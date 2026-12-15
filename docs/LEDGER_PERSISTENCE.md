# Persistent CPU Ledger (RC2 Phase 1)

**Status: QNX_TESTED and REAL_HARDWARE_TESTED for process restarts of `irqf-ledgerd` (build 29). Reboot persistence is NOT tested** (rebooting the Pi needs approval). A different boot is only *simulated* with the test option `-X`.

## 1. Problem
In RC1 the admission ledger (`irqf-ledgerd`, `/dev/irqf/ledger`) lived in RAM. If the service restarted, every admitted interrupt load was forgotten while the drivers that held those admissions kept running. A new client could then be admitted on top of them and over-commit the CPU budget (T3/I2).

## 2. Design

### 2.1 What is persisted (`ledger/irqf_ledger_store.{h,c}`)
One fixed-size record of 1620 bytes, encoded byte by byte in little-endian order, so it does not depend on struct padding:

| Part | Content |
|---|---|
| Header, 48 B | magic `IRQL`, version 1, header length, total length, entry count, **sequence number** (u64), **boot identity** (u64), ncpu, next_id, reserved (must be 0) |
| cap_ppm | 8 × u32, the per-CPU caps (0 beyond ncpu) |
| entries | 32 × 48 B: used, class, id, cpu, **owner pid**, cost_ns, tau_ns (current, possibly stretched), tau_min_ns, tau_max_ns |
| CRC | CRC-32/ISO-HDLC over every preceding byte (check value `0xCBF43926`, unit-tested) |

A `_Static_assert` pins the size, so any layout change forces a version bump.

### 2.2 Validation on load: nothing is trusted
`irqf_lstore_decode` returns one of `OK`, `ABSENT`, `SHORT` (truncated or wrong length), `BADMAGIC`, `BADVERSION`, `BADCRC`, `INVALID` or `IOERR`. A record with a correct CRC is still rejected as `INVALID` if any field violates an invariant:
- ncpu must be 1..8, and each cap 1..10^6 for active CPUs and 0 beyond them.
- Reserved bytes must be 0, and unused entries entirely zero.
- Every used entry must have: class ≤ 2, a unique non-zero id, cpu < ncpu, owner pid ≥ 0, cost in 1..10 s, and 0 < tau_min ≤ tau ≤ tau_max ≤ 10 s.

So a wrong-but-checksummed record cannot inject impossible arithmetic.

### 2.3 Durable write (`irqf_lstore_save`)
Two slots, `ledger.A` and `ledger.B`; the slot is chosen by `seq & 1`, so consecutive saves alternate. Each save:
1. `open(<slot>.tmp, O_CREAT|O_TRUNC, 0600)`, write all bytes, `fsync`.
2. `close`, then `rename(<slot>.tmp, <slot>)`. The rename is atomic.
3. `open(dir)` + `fsync(dir)`, so the rename itself is durable.

A crash at any step leaves either the old content of that slot or the new one, and the other slot always holds the previous sequence number. The load path takes the valid slot with the higher `seq`. This is the B5 p.210 rule ("never destroy the only good copy before the new one is complete", K42) applied to a data record.

*Honest gap:* the result of the directory `fsync` is ignored (`(void)fsync(dfd)`). It has not been verified that the QNX filesystem under `/data` gives the rename durability that the directory fsync requests. That could only be shown with a power cut during a write, which was not performed (KNOWN_LIMITATIONS L-36).

### 2.4 Restore policy (`qnx/irqf_ledgerd.c`)

| Situation at start | Behaviour | Why |
|---|---|---|
| No files | Start empty and write seq 1 | First start |
| Newest slot corrupt or truncated | Use the older valid slot; the next save overwrites the bad slot with a **higher** seq | One-step-old state is the best evidence available |
| Both slots invalid | Start **EMPTY** with a warning; the sequence restarts | Fail safe: running drivers keep their own interrupt budget (the governor does not depend on the ledger), and no impossible state is accepted |
| Record from **another boot** (boot identity ≠ `SYSPAGE_ENTRY(qtime)->boot_time`) | Restore **nothing**; keep `next_id` | After a reboot no admitted process can still exist |
| Owner pid no longer exists (`kill(pid,0)` = ESRCH) | Drop that entry ("dropped N stale") | Its load is gone |
| Owner alive | Restore the entry as an **ORPHAN**: same id, same stretched tau, owner recorded | Its driver still runs and still consumes the budget; forgetting it would over-commit |
| Restored load exceeds a (lowered) cap | Keep it and warn; no new admission fits | Never evict a running load silently |

The startup order is: restore as root, then `mkdir` and `chown` the state directory to the `-u` identity, persist the restored view (which also proves the directory is writable; failure exits 1), attach, then drop privileges.

### 2.5 No double admission
- **Adoption.** If the same pid admits exactly the same load (cpu, class, cost, tau_min, tau_max) while an ORPHAN entry of that pid exists, the entry is **adopted** by the new descriptor ("ok adopt id=N") instead of being admitted a second time (`irqf_proto_exec_as`, `irqf_ledger_find_orphan`).
- **Other processes** are subject to the cap as usual, and the restored orphan already occupies its share.
- **Released clients** (descriptor closed, or ownerless orphan swept) are removed, and that removal is persisted before anything else happens.
- **Orphan sweep.** A 1 s timer pulse in ledgerd releases orphans whose owner has exited, so a driver that never re-admits (the RC2 driver does not reconnect) gives its budget back when it exits.
- **Persist before acknowledging.** Every state change (admit, adopt, release, sweep) is saved *before* the client's `write()` returns. If the save fails, the reply carries `NOT-PERSISTED` and the in-memory state remains authoritative.
- **Overflow safety.** All arithmetic is bounded by `IRQF_LEDGER_MAX_NS` (10 s), as in RC1 audit L-a. The decoder enforces the same bounds.

## 3. Tests

### 3.1 Unit tests (`tests/test_core.c`; 395/395 pass on the target, build 29)
- `test_ledger_store_codec`:
  - Encode/decode round trip, including owner pid and per-CPU utilisation.
  - Buffer-too-small; truncated input (two lengths); bad version; bad magic; a single bit flip giving BADCRC.
  - Three CRC-valid but invalid records (cpu ≥ ncpu, duplicate id, tau > tau_max) all giving INVALID.
  - The CRC-32 check value.
- `test_ledger_store_files` (real files under `/tmp` on QNX):
  - Absent; saves to B then A; load picks the newest.
  - No `.tmp` is left behind.
  - Newest corrupted → older chosen; both bad → none.
  - A new save recovers.
- `test_ledger_adopt`:
  - Owner recorded; orphan matching by pid and parameters.
  - Another pid refused with EBUSY at the cap; same pid adopted without double counting.
  - Close releases.

### 3.2 On-target scenarios
Script `tests/hw/rc2_ledger_persistence.sh`; evidence `evidence/rc2/FINAL_ledger_persistence_build29.txt` (run 2 on build 27 and run 1 on build 26 are kept).

| # | Scenario | Observed (build 29) |
|---|---|---|
| L1 | Clean start | Both slots absent → "none valid"; record written |
| L2 | Admit + save (client process holds a descriptor) | cpu1 160000/200000 ppm, `owner=<pid>` |
| L3 | **ledgerd restart** | "restored id=1 … owner pid …", table shows `ORPHAN(restored)`, utilisation unchanged |
| L4 | Another process asks for the same load | `error 16 refused: no capacity` (no double admission) |
| L5 | Owner re-claims with a new descriptor | `ok adopt id=1 util_ppm=160000`: counted once |
| L6 | Owner releases, then restart | util 0; "restored 0" |
| L7 | Owner exits while ledgerd is down | "dropped 1 stale" |
| L7b | Owner exits after the restore | "released orphan id=3 (owner pid … no longer exists)" within the 1 s sweep |
| L8 | 5 consecutive restarts with a live owner | Restored every time, util constant at 80000, seq increasing |
| L9 | Newest slot: one byte flipped | "slot B bad-crc → using A", the owner's entry restored |
| L12 | Sequence recovery | Next start: both slots OK, B has the higher seq |
| L10 | Both slots truncated to 700 B | "truncated / truncated → none valid … starting EMPTY"; next start loads the new seq 1 |
| L11 | Different boot identity (`-X`, simulation) | "record is from another boot …: no admission is restored" |
| L13 | **Real client**: `devc-irqf -C 1 -l` admits, ledgerd restarted under the running driver, driver exits | Restored with the driver's pid as ORPHAN; driver traffic continued (irqs=120, rx=960); after the driver exits: "released orphan id=1" and util 0 |

Run 1 (build 26) exposed the hardware defect D14 in L13; see `RC2_ENGINEERING_REPORT.md` §4. The ledger behaviour itself was already correct in that run.

## 4. What this does not cover
- **Reboot persistence** is not tested; only a different boot id is simulated. After a real reboot the record is ignored *by design* (§2.4).
- **Power cut during a save** is not tested (L-36).
- **pid reuse:** if an orphan's owner dies and an unrelated process reuses its pid before the 1 s sweep, the entry stays reserved until that process exits. This is conservative: it over-reserves and never over-commits. The window is bounded by the sweep period (L-37).
- **Driver re-admission:** after a ledgerd restart, `devc-irqf` does not reconnect. Its admission survives as an orphan for as long as the driver runs, which is correct, but the driver no longer holds a live descriptor (L-37).
