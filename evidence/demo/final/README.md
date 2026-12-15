# Final verification and demonstration evidence (2026-12-15)

Raw output captured over SSH from the Raspberry Pi 4B (QNX 8.0.0), except F03, which was produced on Windows. Each file starts with a header naming the command. Failing runs are kept.

| File | Content | Result |
|---|---|---|
| F01_pi_integrity_run1_wrong_package_path_3_FAIL.txt (**failed initial attempt**, kept) | Integrity run 1: the rebuild was 9/9 identical, but my script looked for the package manifests in the wrong folder | 3 FAIL (script error) |
| F02_pi_integrity_run2.txt | Rebuild of build 29 into /tmp vs deployed (9/9 identical); RC1 167/167 and RC2 222/222 manifests; deployed = RC2 bin; resources | ALL PASS |
| F03_windows_integrity_packages_source_copies.txt | RC1/RC2 zip hashes and manifests (folder and zip extract); Windows = Pi source 57/57; RC2 bin = deployed | ALL PASS |
| F04_launcher_validation_all_options_and_error_cases.txt | `tests/hw/irqf_demo_validation.sh`, fresh run | 26/26 PASS |
| D01_qnx_version_and_pi_identification.txt | `uname -a`, `pidin info`, interrupt owners, `/data/IRQ-Fence/bin` | — |
| D02_option1_irqfence_startup.txt | Option 1 | PASS |
| D03_option4_telemetry_service_running.txt | Option 4, service running | PASS |
| D04_option2_normal_uart_loopback.txt | Option 2 | PASS |
| D05_option3_synthetic_storm_injection.txt | Option 3 | PASS |
| D06_option4_token_bucket_live_storm.txt | Option 4, live synthetic storm and token timeline | PASS |
| D07_option5_fault_detection_quarantine.txt | Option 5 | PASS |
| D08_option6_recovery_and_fault_latching.txt | Option 6 (6a, 6b, 6c) | PASS |
| D09_option7_persistent_fault_records.txt | Option 7 | PASS |
| D10_option9_regression_suites.txt | Option 9: 395 unit tests plus the RC1 hardware regression | PASS |
| D11_option0_exit_and_resource_check.txt | Option 0 and the final resource check | PASS |
| R01_recheck_after_pi_restart_integrity.txt | Re-check after the Pi restarted by itself (BootTime Dec 15 05:32:48 UTC): integrity | ALL PASS |
| R02_recheck_after_pi_restart_storm_recovery_regression.txt | Re-check after the restart: options 3, 6, 9, 0 | all PASS |
| R03_latest_pi_regression_2026-12-15.txt | **Final verification addendum (2026-12-15, Pi UTC 08:23):** identification, option 9 (395/0 unit tests, full hardware regression including 2930-byte data path, guard hang and false-latch tests, ledger, timer characterization), option 0 and cleanup checks. Captured over SSH after another unplanned Pi restart (BootTime 08:00:24 UTC); not a controlled reboot test | all PASS |

R01, R02 and R03 were captured after the Pi restarted by itself (not rebooted by us). Their timestamps are real UTC; the other files show 1970 (boot-relative clock). Earlier failed attempts of the demo work (T05, V1, V2) are in `evidence/demo/` and indexed in its README. The D steps were run with `tests/hw/final_demo_run.sh <step>`. Each D file ends with `STEP=… EXIT=… DURATION_S=…`.
