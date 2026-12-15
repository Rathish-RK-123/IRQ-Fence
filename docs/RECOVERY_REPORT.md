# Recovery Report: power loss of the Raspberry Pi (2026-12-14)

**Event:** the Pi lost power some time after the last recorded activity (records written 17:22 UTC). It booted at **17:42:52 UTC**; the previous BootTime was 14:21:50. The recovery was read-only, apart from two things:
- copying the latch records into `/data/IRQ-Fence/var/pre_e10/`;
- running the existing driver for the E10 check (§6).

Raw output: `evidence/recovery/`.

## 1. Answers

| Question | Answer | Evidence |
|---|---|---|
| SSH access restored? | **Yes.** Port 22 open via the hotspot; key login as `qnxuser@<PI_OLD_ADDRESS>` (the address at that time; now .82, see section 7) | `R0_readonly_inspection.txt` |
| Target version | `QNX qnxpi 8.0.0 2026/06/05 RaspberryPi4B aarch64le`: still **8.0.0** | same |
| Windows project intact? | **Yes.** 112 files, 816,964 bytes, SHA-256 manifest taken | `IRQ-Fence-backups/recovery_20261214/windows_manifest_sha256.txt` |
| `~/irqf` survived? | **Yes.** All 26 source files are byte-identical (SHA-256) to the Windows copy; no file is unique to either side except build outputs | `R1_pi_manifests.txt` |
| `/data/IRQ-Fence` survived? | **Yes.** `bin/` (4 binaries), `var/` (5 latch records), `logs/` (empty, as before) | `R0`, `R1` |
| Binaries match recorded checksums? | **Yes.** cksums equal build 18 in `evidence/hw/FINAL_regression_set_4.txt` (table below). The `out/` build outputs equal the deployed copies | `R1_pi_manifests.txt` |
| Missing or corrupted files? | **None.** The one "corrupt" record, `irqf_f7.rec`, is the deliberate junk record from test S4 | `R1` |
| Running IRQ-Fence processes / shm | none / none (shm is cleared by boot, as expected) | `R0` |
| Interrupt state | vector 0x99 has 0 owners; console still on 0x7d | `R0` |

### Deployed binaries (build 18)

| Binary | cksum (recorded = now) | SHA-256 (now) |
|---|---|---|
| `devc-irqf` | 1947644636 / 91536 | f31642bf…634df1 |
| `devc-irqf-test` | 1017320440 / 96984 | 3c1b72dd…0dca7b |
| `irqf-guard` | 882470583 / 38376 | b7469cf2…974389 |
| `irqf-test-core` | 1600909675 / 107056 | a6871d5a…07c3 |

### Latch records after the power loss (bytes 0–15 of each)

| File | Content | Meaning (state before the power loss) |
|---|---|---|
| `irqf_s4.rec` | `IRQF 01 00 01 01 … 05` | latched, reason 1, strikes 5 (S4 run d) |
| `irqf_f6.rec` | `… 01 05 02 … 03` | latched, reason 5 (CRASHES), crashes 3 (S3) |
| `irqf_f7.rec` | `IRQFjunk…` | deliberate junk (S4) |
| `irqf_f4.rec`, `irqf_s1.rec` | `… 00 00 …` | unlatched (cleared by SIGHUP in S2) |

## 2. Copies preserved

| Copy | Location |
|---|---|
| Full Windows backup (untouched) | `%USERPROFILE%\Documents\IRQ-Fence-backups\IRQ-Fence_20261214-232122\` (manifest identical to the original) |
| Pi source tree snapshot, incl. `out/` | `%USERPROFILE%\Documents\IRQ-Fence-backups\recovery_20261214\pi_irqf_snapshot\irqf\` |
| Pi deployed binaries (SHA-256 verified after transfer) | `…\recovery_20261214\pi_irqf_snapshot\data_IRQ-Fence_bin\` |
| Latch records as found | on the Pi: `/data/IRQ-Fence/var/pre_e10/`; hex dumps in `evidence/recovery/R1_pi_manifests.txt` |

Nothing was overwritten or deleted on either side.

## 3. Authoritative copy per artifact

| Artifact | Authoritative | Why |
|---|---|---|
| Source code and build scripts | **Windows working copy** (identical to `~/irqf` at recovery time) | Edits are made on Windows and pushed to the Pi |
| Docs, evidence, model | Windows | They exist only there |
| Deployed binaries | `/data/IRQ-Fence/bin` on the Pi | Built there; a copy is kept on Windows |
| Latch records | `/data/IRQ-Fence/var` on the Pi | Runtime data |

## 4. Bonus result: E10 across a real reboot

The power loss was a real reboot, so it allowed the one test that had needed your approval. Results (`evidence/recovery/E10_real_reboot_latch_survival.txt`):

| Record | Result after the reboot |
|---|---|
| `irqf_s4.rec` | started **LATCHED**, reason 1, strikes 5 |
| `irqf_f6.rec` | started **LATCHED**, reason 5, crashes 3 |
| `irqf_f7.rec` | **LATCHED**, reason 6 (corrupt → fail safe) |
| `irqf_s1.rec` (cleared) | ARMED |

- No record was modified, and no interrupt was taken on a latched line.
- **E10 is now REAL_HARDWARE_VERIFIED** for records written before an unplanned power loss.
- It is *not* verified for a power cut *during* a mirror write; that would need fault injection at the right instant.

## 5. Engineering tasks remaining at recovery time (all continued in this session; outcomes in §6)

Each task, and its outcome, is recorded in the sections below.
1. Independent C11 concurrency and seqlock audit (L-10).
2. Interrupt lifecycle and driver safety review.
3. HAM, io-char and ledger components: investigation.
4. Books B3–B6.
5. Rebuild on the target, regression, and verification of the deployed binaries.

## 6. Continued engineering: outcomes

| Task | Outcome | Evidence |
|---|---|---|
| C11 concurrency and seqlock audit | **3 defects fixed**: seqlock payload race (A1/D8, closes L-10), `volatile` phase byte (A2/D9), unsynchronised CRC table (A3/D10). New 4-core stress test: 0 torn snapshots | `qnx_build/native_build_19_audit.txt`, TEST_RESULTS §4 |
| Interrupt lifecycle and driver safety review | **2 defects fixed**. A crash left the UART source enabled (L3/D11: IMSC 0x450 measured → 0 after the fix). Error paths after attach did not release the line (L1/D12). New open limitation: SIGKILL cannot be caught (L-25) | `hw/L3_crash_leaves_source_baseline.txt`, `hw/L3_crash_quiesce_fixed.txt` |
| HAM | **Blocked by the image**: no `ham`, `libham` or headers | `pi/recon_5_ham_iochar_resmgr.txt` |
| io-char `/dev/ser9` | **Blocked by the image**: no `sys/iochar.h` or `libio-char` | same |
| Ledger resource manager (E8) | **Implemented** (`irqf-ledgerd`, resmgr API checked against the 8.0 headers) and **tested on the target**. The driver admits itself before attaching (I2), and the second driver is refused | `qnx_test/E8_*.txt`, `hw/I2_driver_ledger_admission.txt` |
| Books B3–B6 | **Still not read.** No PDF tool or library on the host or the Pi; the install refusal is respected | BOOK_INVENTORY.md |
| Rebuild, regression, verification | Build 22 deployed. Full regression set (T1, R1–R3, S1–S4, L3, I2) PASS on exactly those binaries. Console and vector 0x99 clean; no reboot by Claude (BootTime 17:42:52 is the power-loss boot) | `hw/FINAL_regression_set_6.txt`, `qnx_build/native_build_22_final.txt` |

Final copies: the Windows working copy equals the Pi `~/irqf` source again (re-synced for build 22). The pre-recovery backup and the Pi snapshot are kept unchanged under `IRQ-Fence-backups/`.
## 7. Second power loss and address change (2026-12-15)

| Check | Result | Evidence |
|---|---|---|
| Target reachable? | **.50 timed out.** The Windows hotspot was up (<HOTSPOT_HOST>), but nothing answered at .50. The Pi came back via DHCP at **<PI_ADDRESS>**. ICMP ping is not answered; TCP 22 is open | ecovery2/R2_readonly_inspection_ip82.txt |
| SSH authentication | Key login works (irqfence_qnx; no password used, no retries) | same |
| OS | `QNX qnxpi 8.0.0 2026/06/05-16:21:14EDT RaspberryPi4B aarch64le`. Still **8.0.0**, not 8.0.5. QNX clang 22.1.8 | same |
| New boot | BootTime **Dec 14 19:11:18 UTC 2026** (the second unplanned power cycle; Claude did not reboot it) | same |
| Pi source `~/irqf` | **29/29 files byte-identical** to the pre-edit RC1 baseline backup (`IRQ-Fence-backups/RC1_baseline_20261214-235105`) | same |
| Deployed binaries | **All 5 SHA-256 identical** to build 22 (the baseline backup copy) | same |
| Latch records | All 6 records present and unchanged (f4, f6, f7 junk, s1, s3r, s4); `pre_e10/` copies kept | same |
| Interrupts | 0x99 has no owner; console devc-serminiuart on 0x7d | same |
| Windows copy | Newer: it holds this session's audit edits, which were not yet synced. Newer-over-older is the correct direction, and the older Pi copy is preserved in the backup | IRQ-Fence-backups/RC1_baseline_20261214-235105/pi_irqf |

**Configuration:**
- The target is now a single variable, `IRQF_PI_HOST=<PI_ADDRESS>`, in `build/pi_target.conf`.
- Operational scripts and guides were updated to use it.
- Historical documents are annotated.
- Raw evidence is unchanged; see `evidence/TARGET_ADDRESS_NOTE.md`.