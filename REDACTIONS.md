# Redactions made for the public release

This public copy differs from the private working tree only in the lines listed below. Nothing else was changed, and no secret was found:
- no passwords, tokens, API keys, private keys or email addresses;
- the SSH key is referenced by file name only and is not included.

| Replaced | With | Where |
|---|---|---|
| Windows user profile path and user name | `%USERPROFILE%` / `<user>` | docs and raw evidence |
| Windows computer name | `<PC>` | raw evidence (one line) |
| Pi LAN address (Windows-hotspot subnet) | `<PI_ADDRESS>` | docs, `build/pi_target.conf`, `build/deploy.ps1`, `build/recon_pi.sh` |
| Hotspot host, obsolete Pi addresses, PC Wi-Fi address, subnet | `<HOTSPOT_HOST>`, `<PI_OLD_ADDRESS>`, `<WIFI_ADDRESS>`, `<HOTSPOT_SUBNET>` | docs |
| SSH host key fingerprint | `<SSH host key fingerprint>` | docs |

**Raw evidence:**
- Raw evidence was otherwise kept verbatim, including the private LAN addresses that appear in captured command output (non-routable hotspot addresses), so the files still show what actually ran.
- The raw evidence files changed below differ from the originals only in the listed line. This is the user name or computer name; no measured value changed.

**To use the scripts:** set your target's address in `build/pi_target.conf` (`IRQF_PI_HOST=<PI_ADDRESS>`), or in `$env:IRQF_PI_HOST`.

## Changed lines

| File | Line | Replaced item |
|---|---|---|
| `build/deploy.ps1` | 11 | Pi LAN address |
| `build/pi_target.conf` | 2 | Windows hotspot host address |
| `build/pi_target.conf` | 4 | Pi LAN address |
| `build/recon_pi.sh` | 4 | Pi LAN address |
| `docs/BOOK_INVENTORY.md` | 3 | Windows user profile path |
| `docs/BUILD_GUIDE.md` | 10 | Pi LAN address |
| `docs/BUILD_GUIDE.md` | 52 | Pi LAN address |
| `docs/DEPLOYMENT_GUIDE.md` | 9 | Pi LAN address |
| `docs/ENVIRONMENT_ASSESSMENT.md` | 22 | Pi LAN address; Windows hotspot host address |
| `docs/ENVIRONMENT_ASSESSMENT.md` | 23 | Pi LAN address; SSH host key fingerprint |
| `docs/FINAL_ENVIRONMENT_ASSESSMENT.md` | 20 | Pi LAN address |
| `docs/KNOWN_LIMITATIONS.md` | 30 | Pi LAN address |
| `docs/ONE_DAY_IMPLEMENTATION_PLAN.md` | 11 | Pi LAN address; obsolete Pi address |
| `docs/ONE_DAY_IMPLEMENTATION_PLAN.md` | 12 | hotspot subnet; Windows hotspot host address; PC Wi-Fi address |
| `docs/PROJECT_HISTORY.md` | 71 | Pi LAN address |
| `docs/PROJECT_RECOVERY_AND_BASELINE.md` | 7 | Windows user profile path |
| `docs/PROJECT_RECOVERY_AND_BASELINE.md` | 8 | Windows user profile path |
| `docs/PROJECT_RECOVERY_AND_BASELINE.md` | 9 | Windows user profile path |
| `docs/RC2_BASELINE.md` | 15 | Windows user profile path |
| `docs/RECOVERY_REPORT.md` | 13 | obsolete Pi address |
| `docs/RECOVERY_REPORT.md` | 45 | Windows user profile path |
| `docs/RECOVERY_REPORT.md` | 46 | Windows user profile path |
| `docs/RECOVERY_REPORT.md` | 102 | Pi LAN address; Windows hotspot host address |
| `docs/RECOVERY_REPORT.md` | 113 | Pi LAN address |
| `docs/TECHNICAL_FEASIBILITY.md` | 10 | Windows user profile path |
| `docs/TECHNICAL_FEASIBILITY.md` | 16 | Pi LAN address; obsolete Pi address |
| `docs/TECHNICAL_FEASIBILITY.md` | 17 | Windows hotspot host address; PC Wi-Fi address |
| `docs/VIDEO_DEMONSTRATION_GUIDE.md` | 18 | Pi LAN address |
| `docs/VIDEO_DEMONSTRATION_GUIDE.md` | 22 | Pi LAN address |
| `evidence/demo/final/F03_windows_integrity_packages_source_copies.txt` | 1 | Windows computer name |
| `evidence/env/host_tools.txt` | 9 | Windows user profile path |
| `evidence/rc2/P0_rc1_preservation_check.txt` | 38 | Windows user profile path |
