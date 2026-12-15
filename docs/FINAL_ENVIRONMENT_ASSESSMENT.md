# Final environment assessment (RC1)

The target was inspected read-only: `evidence/rc1/P0_P1_readonly_target_inspection.txt`, `headers_rc1_apis.txt`, and after the second power loss `evidence/recovery2/R2_readonly_inspection_ip82.txt`.

## 1. Version: 8.0.0, not 8.0.5

| Source | Value |
|---|---|
| `uname -a` | `QNX qnxpi 8.0.0 2026/06/05-16:21:14EDT RaspberryPi4B aarch64le` |
| `pidin info` | `CPU:AARCH64 Release:8.0.0` |
| `/proc/boot/build` | Release 8.0.0 |

The directive names QNX **8.0.5**. Every source we could read reports **8.0.0**, and no 8.0.5 package, SDP or image was found. **All results in this repository are for QNX 8.0.0.** Compatibility with 8.0.5 is *not* claimed: it was neither tested nor inferable from headers. Upgrading needs approval and was not done.

## 2. Target

| Item | Value |
|---|---|
| Board | Raspberry Pi 4B, BCM2711, 4 × Cortex-A72 at 1500 MHz, 8 GB (about 7.4 GB free) |
| Address | **<PI_ADDRESS>** (DHCP on the Windows hotspot; earlier .50 and .42 are obsolete). Variable `IRQF_PI_HOST`, file `build/pi_target.conf`. ICMP is not answered; TCP 22 is open |
| Access | SSH key, `qnxuser` (uid 1000); `sudo -n` passwordless. No password stored anywhere |
| Storage | `/data` on qnx6, about 18 GB free |
| Clock | ClockPeriod 1 ms (read only, unchanged). There is no RTC battery, so the wall clock lags after a power loss (timestamps in evidence are target time) |
| Console | `devc-serminiuart` on vector **0x7d**: never touched |
| IRQ-Fence line | PL011 UART2 at 0xfe201400, vector **153 (0x99)**: unowned before and after every run |
| Power events | Two unplanned power losses (2026-12-14 17:42 and Dec 14 19:11 target time). Project data survived both byte-for-byte (RECOVERY_REPORT §1, §7) |

## 3. Toolchain and facilities

| Facility | Status | Effect on IRQ-Fence |
|---|---|---|
| QNX clang 22.1.8 (`cc`), GNU Make 4.4.1 on target | Available | Native build, `-Werror`, both variants |
| QNX SDP / `qcc` on Windows | **Absent** | No cross-build; the Windows host has no C compiler at all |
| `-fsanitize=thread/address/undefined` | **Unsupported** for aarch64-unknown-qnx | Concurrency verified by 4-core stress tests instead (0 torn, 0 wrong) |
| HAM (`ham`, `<ha/ham.h>`) | **Absent** | Alternative supervisor `irqf-guard` (SUPERVISION_AND_RECOVERY.md) |
| io-char (`<sys/iochar.h>`, libio-char) | **Absent** | `/dev/ser9` is a raw iofunc resource manager, not a termios device |
| secpol headers/tools | **Absent** | Least privilege via `procmgr_ability` + setuid/setgid (`-u`) |
| `procmgr_ability`, `InterruptAttachEvent`, `iofunc`/`dispatch`, `TimerCreate` | Present (headers checked) | Used |
| PDF tools (host and target) | Absent; Windows' built-in WinRT PDF renderer was used for page images | Partial book reading (BOOK_INVENTORY) |

## 4. Not done (needs approval or hardware)

Reboot, OS upgrade, boot-script changes (needed for automatic guard start), pin-mux changes (needed for external UART wiring), clock-period change, and an external logic analyser or oscilloscope for kernel latency.
