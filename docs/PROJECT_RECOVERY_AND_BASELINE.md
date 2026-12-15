# Project recovery and baseline (RC1)

## 1. Backups taken before any RC1 edit (none deleted or overwritten)

| Backup | Content | Verified |
|---|---|---|
| `%USERPROFILE%\Documents\IRQ-Fence-backups\recovery_20261214\` | Manifest after the first power loss | SHA-256 manifest |
| `%USERPROFILE%\Documents\IRQ-Fence-backups\IRQ-Fence_20261214-232122\` | Full Windows tree | robocopy rc 1 (success) |
| `%USERPROFILE%\Documents\IRQ-Fence-backups\RC1_baseline_20261214-235105\` | Windows tree (134 files and manifest), `pi_irqf` source snapshot, `pi_deployed_bin` (build 22) | diff 0 against source |
| Pi `/data/IRQ-Fence/bin_prev/20261214T191730Z/` | Build 22 binaries | sha256 |
| Pi `/data/IRQ-Fence/bin_prev/20261214T192636Z/` | Build 24 binaries | sha256 |
| Pi `/data/IRQ-Fence/var/pre_e10/` | Latch records before E10 | — |

## 2. Tree comparison at baseline

- Windows and Pi `~/irqf`: 29 source files, **0 mismatches** (SHA-256).
- Deployed binaries matched build 22 exactly.
- After the second power loss and the address change to .82, all 29 sources and 5 binaries were again identical to the baseline, and the 6 records were unchanged (RECOVERY_REPORT §7).

## 3. Rules followed

- No directory was cleaned, reset or recreated.
- Older files never overwrote newer ones.
- Every deploy first copies the old binaries to `bin_prev/<UTC stamp>/`.
- Failed runs are kept, for example `evidence/rc1/T_load_defect_full_output.txt` (D13) and the annotated D1/D2/D5 notes.
- Evidence recorded against .50 or .42 is annotated, not rewritten (`evidence/TARGET_ADDRESS_NOTE.md`).

## 4. Build lineage since the baseline

| Build | What changed | Result |
|---|---|---|
| 22 | Baseline (FINAL_regression_set_6) | all PASS |
| 23 | Audit fixes, ring, data path, guard heartbeat (compile only) | 270/270 |
| 24 | Deployed; D1–D7 hardware validation | 270/270; D1–D7 as recorded |
| 25 | D13 fix (FIFO default, `-S`), `irqf-ledgerd -u`, `irqf-timing` deployed | 270/270; full RC1 regression PASS (`evidence/rc1/FINAL_regression_rc1_build25.txt`) |
